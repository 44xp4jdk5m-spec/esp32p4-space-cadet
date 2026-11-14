#include "sc_synth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "sc_synth";

#define SYNTH_MAX_PLAYERS 4
#define SYNTH_VOICES      24
/* Per-voice headroom: 12 voices at full velocity must not clip the mixer. */
#define SYNTH_VOL_SHIFT   1

/* Envelope domain.  A Q15 (0..32768) envelope cannot express slow decays:
 * `env -= env >> shift` would subtract 0 for shift >= 16 and the voice would
 * never release, which is exactly what turned the drum track into a drone.
 * 30 bits gives ~1e9 steps, so exponential decay works from shift 10 to 24. */
#define ENV_MAX        (1 << 30)
#define ENV_MIN        (1 << 16) /* voice is killed below -54 dB */
#define ENV_ATTACK_INC (ENV_MAX / 128)
#define SYNTH_TABLE       512         /* samples per single cycle */
#define SYNTH_TABLE_MASK  (SYNTH_TABLE - 1)
#define SYNTH_NTIMBRE     4
#define SYNTH_MAX_EVENTS  40000

enum { EV_NOTE_ON = 0, EV_NOTE_OFF, EV_PROGRAM, EV_CC };

typedef struct {
    uint32_t t; /* absolute sample position */
    uint8_t kind;
    uint8_t ch;
    uint8_t d1;
    uint8_t d2;
} synth_ev_t;

typedef struct {
    uint32_t tick;
    uint32_t seq;
    uint8_t kind;
    uint8_t ch;
    uint8_t d1;
    uint8_t d2;
    uint8_t  pad[4];
} raw_ev_t;

typedef struct {
    int used;
    int rate;
    synth_ev_t *ev;
    uint32_t count;
    uint32_t length; /* total samples */
} synth_song_t;

static synth_song_t s_songs[SYNTH_MAX_PLAYERS];
static int16_t s_table[SYNTH_NTIMBRE][SYNTH_TABLE];
static int s_volume = 128;
static bool s_tables_ready;

/* ------------------------------------------------------------------ voices */
typedef struct {
    uint8_t active;
    uint8_t note;
    uint8_t ch;
    uint8_t timbre;
    uint8_t sustain_hold;
    uint8_t attacking;   /* envelope still ramping up */
    uint8_t releasing;   /* note off received -> fast release */
    uint8_t pad;
    uint32_t phase;
    uint32_t inc;
    int32_t env;         /* 0..ENV_MAX */
    int32_t gain;        /* Q12 */
    int8_t decay_shift;
    uint8_t pad2[3];
} synth_voice_t;

static synth_voice_t s_voices[SYNTH_VOICES];
static uint8_t s_program[16];
static uint8_t s_sustain[16];
static uint8_t s_chan_vol[16];
static uint8_t s_chan_pan[16];

static struct {
    int song;
    int loops;
    uint32_t pos;
    uint32_t idx;
    bool playing;
} s_player = {.song = -1, .loops = 0};

static const int16_t s_program_timbre[128] = {
    0, 0, 0, 0, 0, 0, 0, 0,   /* piano */
    0, 0, 0, 0, 0, 0, 0, 0,   /* chromatic percussion */
    1, 1, 1, 1, 1, 1, 1, 1,   /* organ */
    0, 0, 0, 0, 0, 0, 0, 0,   /* guitar -> plucked */
    2, 2, 2, 2, 2, 2, 2, 2,   /* bass */
    1, 1, 1, 1, 1, 1, 1, 1,   /* strings */
    1, 1, 1, 1, 1, 1, 1, 1,   /* ensemble */
    3, 3, 3, 3, 3, 3, 3, 3,   /* brass */
    3, 3, 3, 3, 3, 3, 3, 3,   /* reed */
    1, 1, 1, 1, 1, 1, 1, 1,   /* pipe */
    3, 3, 3, 3, 3, 3, 3, 3,   /* synth lead */
    1, 1, 1, 1, 1, 1, 1, 1,   /* synth pad */
    1, 1, 1, 1, 1, 1, 1, 1,   /* synth fx */
    1, 1, 1, 1, 1, 1, 1, 1,   /* ethnic */
    3, 3, 3, 3, 3, 3, 3, 3,   /* percussive */
    2, 2, 2, 2, 2, 2, 2, 2,   /* sound fx -> low */
};

/* Decay rate (in samples >> shift) per timbre. */
static const int8_t s_timbre_decay[SYNTH_NTIMBRE] = { 15, 21, 17, 16 };

/* GM channel 10 (index 9) is percussion: no pitch, just short blips. */
#define SYNTH_DRUM_CH   9
#define DRUM_DECAY      12 /* ~85 ms at 48 kHz */

static void build_tables(void)
{
    if (s_tables_ready)
        return;

    for (int n = 0; n < SYNTH_TABLE; n++)
    {
        const double ph = 2.0 * M_PI * n / SYNTH_TABLE;
        /* 0: bright plucked (piano / guitar) */
        double v = sin(ph) + 0.45 * sin(2 * ph) + 0.22 * sin(3 * ph) + 0.11 * sin(4 * ph);
        s_table[0][n] = (int16_t)(v * 11000.0);
        /* 1: sustained organ / pad (odd harmonics) */
        v = sin(ph) + 0.35 * sin(3 * ph) + 0.18 * sin(5 * ph);
        s_table[1][n] = (int16_t)(v * 14000.0);
        /* 2: bass (near sine, a little body) */
        v = sin(ph) + 0.22 * sin(2 * ph);
        s_table[2][n] = (int16_t)(v * 17000.0);
        /* 3: lead / brass (band limited saw) */
        v = 0;
        for (int k = 1; k <= 6; k++)
            v += sin(k * ph) / k;
        s_table[3][n] = (int16_t)(v * 7000.0);
    }
    s_tables_ready = true;
}

static void *psram_alloc(size_t bytes)
{
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!p)
        p = malloc(bytes);
    return p;
}

/* ------------------------------------------------------------ SMF parsing */
static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t rd_var(const uint8_t *p, uint32_t *len, uint32_t avail)
{
    uint32_t v = 0, i = 0;
    while (i < avail && i < 4)
    {
        uint8_t b = p[i++];
        v = (v << 7) | (b & 0x7F);
        if (!(b & 0x80))
            break;
    }
    *len = i;
    return v;
}

static int raw_cmp(const void *a, const void *b)
{
    const raw_ev_t *x = (const raw_ev_t *)a;
    const raw_ev_t *y = (const raw_ev_t *)b;
    if (x->tick != y->tick)
        return x->tick < y->tick ? -1 : 1;
    return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

int sc_synth_load(const char *path, int out_rate)
{
    build_tables();

    FILE *f = fopen(path, "rb");
    if (!f)
    {
        ESP_LOGW(TAG, "cannot open %s", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 14)
    {
        fclose(f);
        return -1;
    }
    uint8_t *buf = psram_alloc((size_t)size);
    if (!buf)
    {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, (size_t)size, f) != (size_t)size)
    {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (memcmp(buf, "MThd", 4) != 0)
    {
        ESP_LOGW(TAG, "%s is not an SMF file", path);
        free(buf);
        return -1;
    }

    uint32_t hdr_len = rd_be32(buf + 4);
    uint16_t ntracks = (uint16_t)((buf[10] << 8) | buf[11]);
    uint16_t division = (uint16_t)((buf[12] << 8) | buf[13]);
    if (division & 0x8000)
    {
        ESP_LOGW(TAG, "SMPTE time division unsupported");
        free(buf);
        return -1;
    }

    raw_ev_t *raw = psram_alloc(sizeof(raw_ev_t) * SYNTH_MAX_EVENTS);
    if (!raw)
    {
        free(buf);
        return -1;
    }
    uint32_t raw_count = 0;
    uint32_t seq = 0;

    const uint8_t *p = buf + 8 + hdr_len;
    const uint8_t *end = buf + size;

    for (int tr = 0; tr < ntracks && p + 8 <= end; tr++)
    {
        if (memcmp(p, "MTrk", 4) != 0)
        {
            /* skip unknown chunk */
            uint32_t clen = rd_be32(p + 4);
            p += 8 + clen;
            continue;
        }
        uint32_t clen = rd_be32(p + 4);
        const uint8_t *tp = p + 8;
        const uint8_t *tend = tp + clen;
        if (tend > end)
            tend = end;

        uint32_t tick = 0;
        uint8_t running = 0;

        while (tp < tend)
        {
            uint32_t vl;
            uint32_t delta = rd_var(tp, &vl, (uint32_t)(tend - tp));
            tp += vl;
            tick += delta;
            if (tp >= tend)
                break;

            uint8_t status = *tp;
            if (status & 0x80)
                tp++;
            else
                status = running; /* running status */

            if (status < 0x80)
                break; /* corrupt */

            if (status == 0xFF)
            {
                if (tp + 1 > tend)
                    break;
                uint8_t meta = tp[0];
                tp++;
                uint32_t len;
                uint32_t ml = rd_var(tp, &len, (uint32_t)(tend - tp));
                tp += ml;
                if (tp + len > tend)
                    break;
                if (meta == 0x51 && len == 3 && raw_count < SYNTH_MAX_EVENTS)
                {
                    /* tempo in microseconds per quarter note */
                    uint32_t us = ((uint32_t)tp[0] << 16) | ((uint32_t)tp[1] << 8) | tp[2];
                    raw[raw_count].tick = tick;
                    raw[raw_count].seq = seq++;
                    raw[raw_count].kind = 0xFE;
                    raw[raw_count].ch = 0;
                    raw[raw_count].d1 = (uint8_t)(us >> 16);
                    raw[raw_count].d2 = (uint8_t)(us >> 8);
                    raw[raw_count].pad[0] = (uint8_t)us;
                    raw_count++;
                }
                else if (meta == 0x2F)
                {
                    /* end of track */
                    tp += len;
                    break;
                }
                tp += len;
                continue;
            }

            if (status == 0xF0 || status == 0xF7)
            {
                uint32_t len;
                uint32_t ml = rd_var(tp, &len, (uint32_t)(tend - tp));
                tp += ml + len;
                continue;
            }

            running = status;
            uint8_t type = status & 0xF0;
            uint8_t ch = status & 0x0F;
            int nbytes = (type == 0xC0 || type == 0xD0) ? 1 : 2;
            if (tp + nbytes > tend)
                break;
            uint8_t d1 = tp[0];
            uint8_t d2 = nbytes > 1 ? tp[1] : 0;
            tp += nbytes;

            if (raw_count >= SYNTH_MAX_EVENTS)
                continue;

            raw_ev_t *e = &raw[raw_count];
            e->tick = tick;
            e->seq = seq++;
            e->ch = ch;
            e->d1 = d1;
            e->d2 = d2;
            switch (type)
            {
            case 0x90: e->kind = d2 > 0 ? EV_NOTE_ON : EV_NOTE_OFF; break;
            case 0x80: e->kind = EV_NOTE_OFF; break;
            case 0xB0: e->kind = EV_CC; break;
            case 0xC0: e->kind = EV_PROGRAM; break;
            default:   e->kind = 0xFF; break; /* ignored */
            }
            if (e->kind != 0xFF)
                raw_count++;
        }
        /* continue with the next chunk after this track */
        p = tend;
    }

    free(buf);

    if (raw_count == 0)
    {
        free(raw);
        return -1;
    }

    qsort(raw, raw_count, sizeof(raw_ev_t), raw_cmp);

    synth_ev_t *ev = psram_alloc(sizeof(synth_ev_t) * raw_count);
    if (!ev)
    {
        free(raw);
        return -1;
    }

    /* Convert ticks -> samples honouring tempo changes. */
    double tempo = 500000.0; /* us per quarter note */
    uint32_t last_tick = 0;
    double acc = 0.0;
    const double ticks_per_sample_q = (double)division;
    uint32_t out = 0;
    for (uint32_t i = 0; i < raw_count; i++)
    {
        raw_ev_t *r = &raw[i];
        if (r->tick > last_tick)
        {
            const double dt = (double)(r->tick - last_tick);
            acc += dt * (tempo / 1e6) * (double)out_rate / ticks_per_sample_q;
            last_tick = r->tick;
        }
        if (r->kind == 0xFE)
        {
            tempo = (double)(((uint32_t)r->d1 << 16) | ((uint32_t)r->d2 << 8) | r->pad[0]);
            continue;
        }
        ev[out].t = (uint32_t)acc;
        ev[out].kind = r->kind;
        ev[out].ch = r->ch;
        ev[out].d1 = r->d1 & 0x7F;
        ev[out].d2 = r->d2 & 0x7F;
        out++;
    }
    free(raw);

    if (out == 0)
    {
        free(ev);
        return -1;
    }

    for (int i = 0; i < SYNTH_MAX_PLAYERS; i++)
    {
        if (!s_songs[i].used)
        {
            s_songs[i].used = 1;
            s_songs[i].rate = out_rate;
            s_songs[i].ev = ev;
            s_songs[i].count = out;
            s_songs[i].length = ev[out - 1].t + out_rate / 2;
            ESP_LOGI(TAG, "loaded %s: %u events, %.1f s", path, (unsigned)out,
                     ev[out - 1].t / (double)out_rate);
            return i;
        }
    }
    free(ev);
    return -1;
}

void sc_synth_free(int handle)
{
    if (handle < 0 || handle >= SYNTH_MAX_PLAYERS)
        return;
    if (s_player.song == handle)
        sc_synth_halt();
    free(s_songs[handle].ev);
    memset(&s_songs[handle], 0, sizeof(s_songs[handle]));
}

void sc_synth_halt(void)
{
    s_player.playing = false;
    for (int i = 0; i < SYNTH_VOICES; i++)
        s_voices[i].active = 0;
}

void sc_synth_play(int handle, int loops)
{
    if (handle < 0 || handle >= SYNTH_MAX_PLAYERS || !s_songs[handle].used)
        return;
    sc_synth_halt();
    s_player.song = handle;
    s_player.loops = loops;
    s_player.pos = 0;
    s_player.idx = 0;
    s_player.playing = true;
    for (int i = 0; i < 16; i++)
    {
        s_program[i] = 0;
        s_sustain[i] = 0;
        s_chan_vol[i] = 100;
        s_chan_pan[i] = 64;
    }
}

void sc_synth_set_volume(int volume)
{
    if (volume < 0)
        volume = 0;
    if (volume > 128)
        volume = 128;
    s_volume = volume;
}

bool sc_synth_playing(void)
{
    return s_player.playing;
}

int sc_synth_active_voices(void)
{
    int n = 0;
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (s_voices[i].active)
            n++;
    return n;
}

void sc_synth_debug(int *chans, int32_t *envs, int max)
{
    int k = 0;
    for (int i = 0; i < SYNTH_VOICES && k < max; i++)
    {
        if (!s_voices[i].active)
            continue;
        chans[k] = s_voices[i].ch | (s_voices[i].note << 8) | (s_voices[i].decay_shift << 16);
        envs[k] = s_voices[i].env;
        k++;
    }
    while (k < max)
    {
        chans[k] = -1;
        envs[k] = 0;
        k++;
    }
}

/* --------------------------------------------------------------- playback */
static uint32_t note_inc(int note, int rate)
{
    /* freq = 440 * 2^((note-69)/12);  inc = freq/rate * TABLE (phase 32.32) */
    const double f = 440.0 * pow(2.0, (note - 69) / 12.0);
    return (uint32_t)(f * SYNTH_TABLE / (double)rate * 65536.0);
}

static void voice_off(synth_voice_t *v, bool sustain)
{
    if (!v->active)
        return;
    if (sustain)
    {
        v->sustain_hold = 1;
        return;
    }
    v->releasing = 1; /* fast release, whatever the timbre */
    v->sustain_hold = 0;
}

static void note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    if (vel == 0)
    {
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s_voices[i].active && s_voices[i].ch == ch && s_voices[i].note == note)
                voice_off(&s_voices[i], s_sustain[ch]);
        return;
    }

    /* retrigger the same note if it is already sounding */
    synth_voice_t *slot = NULL;
    for (int i = 0; i < SYNTH_VOICES; i++)
    {
        synth_voice_t *v = &s_voices[i];
        if (v->active && v->ch == ch && v->note == note)
        {
            slot = v;
            break;
        }
    }
    if (!slot)
    {
        int32_t quietest = 0x7FFFFFFF;
        for (int i = 0; i < SYNTH_VOICES; i++)
        {
            synth_voice_t *v = &s_voices[i];
            if (!v->active)
            {
                slot = v;
                break;
            }
            if (v->env < quietest)
            {
                quietest = v->env;
                slot = v;
            }
        }
    }
    if (!slot)
        return;

    const int timbre = s_program_timbre[s_program[ch]];
    slot->active = 1;
    slot->note = note;
    slot->ch = ch;
    slot->timbre = (uint8_t)timbre;
    slot->sustain_hold = 0;
    slot->attacking = 1;
    slot->releasing = 0;
    slot->phase = 0;
    slot->inc = note_inc(note, s_songs[s_player.song].rate);
    slot->env = 0;
    slot->decay_shift = s_timbre_decay[timbre];

    int32_t gain = (int32_t)vel * 4096 / 127;
    gain = gain * s_chan_vol[ch] / 127;
    gain = gain * s_volume / 128;

    if (ch == SYNTH_DRUM_CH)
    {
        /* drums have no pitch: keep the note's rough "size", hit and die */
        slot->timbre = (note >= 42) ? 3 : 2;
        slot->decay_shift = DRUM_DECAY;
        gain = gain * 3 / 4;
    }

    slot->gain = gain >> SYNTH_VOL_SHIFT;
}

static void handle_event(const synth_ev_t *e)
{
    switch (e->kind)
    {
    case EV_NOTE_ON:  note_on(e->ch, e->d1, e->d2); break;
    case EV_NOTE_OFF: note_on(e->ch, e->d1, 0); break;
    case EV_PROGRAM:  s_program[e->ch & 15] = e->d1; break;
    case EV_CC:
        switch (e->d1)
        {
        case 7:   s_chan_vol[e->ch & 15] = e->d2; break;
        case 10:  s_chan_pan[e->ch & 15] = e->d2; break;
        case 64:
            if (e->d2 < 64 && s_sustain[e->ch & 15])
            {
                for (int i = 0; i < SYNTH_VOICES; i++)
                    if (s_voices[i].active && s_voices[i].ch == (e->ch & 15) &&
                        s_voices[i].sustain_hold)
                        voice_off(&s_voices[i], false);
            }
            s_sustain[e->ch & 15] = e->d2 >= 64 ? 1 : 0;
            break;
        case 120: /* all sound off */
        case 123: /* all notes off */
            for (int i = 0; i < SYNTH_VOICES; i++)
                if (s_voices[i].active && s_voices[i].ch == (e->ch & 15))
                    voice_off(&s_voices[i], false);
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
}

/* Soft knee so dense chords compress instead of squaring off. */
static inline int32_t synth_soft(int32_t v)
{
    const int32_t knee = 20000;
    if (v > knee)
        v = knee + (v - knee) / 4;
    else if (v < -knee)
        v = -knee + (v + knee) / 4;
    return v;
}

void sc_synth_mix(int32_t *acc_l, int32_t *acc_r, int frames)
{
    if (!s_player.playing)
        return;
    synth_song_t *song = &s_songs[s_player.song];
    if (!song->used)
        return;

    for (int n = 0; n < frames; n++)
    {
        while (s_player.idx < song->count && song->ev[s_player.idx].t <= s_player.pos)
        {
            handle_event(&song->ev[s_player.idx]);
            s_player.idx++;
        }
        if (s_player.idx >= song->count)
        {
            /* restart / stop at the end of the sequence */
            if (s_player.loops != 0)
            {
                for (int i = 0; i < SYNTH_VOICES; i++)
                    voice_off(&s_voices[i], false);
                s_player.pos = 0;
                s_player.idx = 0;
                for (int i = 0; i < 16; i++)
                    s_sustain[i] = 0;
            }
            else
            {
                /* playback finished: release every voice so nothing drones on */
                s_player.playing = false;
                for (int i = 0; i < SYNTH_VOICES; i++)
                    voice_off(&s_voices[i], false);
                break;
            }
        }

        int32_t l = 0, r = 0;
        for (int i = 0; i < SYNTH_VOICES; i++)
        {
            synth_voice_t *v = &s_voices[i];
            if (!v->active)
                continue;

            const int16_t *tab = s_table[v->timbre];
            const uint32_t pi = v->phase >> 16;
            const uint32_t pf = (v->phase >> 8) & 0xFF;
            const int32_t s0 = tab[pi & SYNTH_TABLE_MASK];
            const int32_t s1 = tab[(pi + 1) & SYNTH_TABLE_MASK];
            int32_t s = (s0 + (((s1 - s0) * (int32_t)pf) >> 8)) * (v->env >> 15) >> 15;
            s = (s * v->gain) >> 12;

            /* pan: 0 = left .. 127 = right, Q12 */
            const int32_t pan = s_chan_pan[v->ch & 15];
            const int32_t gl = (pan < 64) ? 4096 : (int32_t)(4096 - (pan - 64) * 64);
            const int32_t gr = (pan > 64) ? 4096 : (int32_t)(4096 - (64 - pan) * 64);
            l += (s * gl) >> 12;
            r += (s * gr) >> 12;

            v->phase += v->inc;

            if (v->attacking)
            {
                v->env += ENV_ATTACK_INC; /* ~2.7 ms attack at 48 kHz */
                if (v->env >= ENV_MAX)
                {
                    v->env = ENV_MAX;
                    v->attacking = 0;
                }
            }
            else
            {
                const int8_t sh = v->releasing ? 10 : v->decay_shift;
                /* +1 keeps decaying below 2^sh instead of stalling forever */
                v->env -= (v->env >> sh) + 1;
                if (v->env < ENV_MIN)
                {
                    v->env = 0;
                    v->active = 0;
                }
            }
        }

        acc_l[n] += synth_soft(l);
        acc_r[n] += synth_soft(r);
        s_player.pos++;
    }
}
