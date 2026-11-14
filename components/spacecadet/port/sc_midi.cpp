/*
 * Music backend for the ESP32-P4 port.
 *
 * The desktop build hands PINBALL.MID to SDL_mixer and lets the OS synth
 * render it.  Here the file is parsed once by sc_synth.c (SMF -> sample
 * accurate event list) and rendered by a small fixed point wavetable
 * synthesiser into the same 48 kHz block the WAV mixer produces.
 *
 * A Mix_Music* is therefore just a tagged sc_synth song id.
 */
#include "pch.h"
#include "midi.h"

#include "pb.h"
#include "sc_synth.h"

#include "esp_log.h"

#include <algorithm>
#include <cctype>

std::vector<Mix_Music*> midi::LoadedTracks{};
Mix_Music* midi::track1 = nullptr;
Mix_Music* midi::track2 = nullptr;
Mix_Music* midi::track3 = nullptr;
MidiTracks midi::active_track = MidiTracks::None;
MidiTracks midi::NextTrack = MidiTracks::None;
int midi::Volume = MIX_MAX_VOLUME;
bool midi::IsPlaying = false;
bool midi::MixOpen = false;

void midi::music_play()
{
	if (!IsPlaying)
	{
		IsPlaying = true;
		play_track(NextTrack, true);
		NextTrack = MidiTracks::None;
	}
}

void midi::music_stop()
{
	if (IsPlaying)
	{
		IsPlaying = false;
		NextTrack = active_track;
		StopPlayback();
	}
}

void midi::StopPlayback()
{
	if (active_track != MidiTracks::None)
	{
		Mix_HaltMusic();
		active_track = MidiTracks::None;
	}
}

int midi::music_init(bool mixOpen, int volume)
{
	MixOpen = mixOpen;
	SetVolume(volume);
	active_track = MidiTracks::None;
	NextTrack = MidiTracks::None;
	IsPlaying = false;
	track1 = track2 = track3 = nullptr;

	if (!MixOpen)
		return 0;

	/* 3D Pinball ships a single song: PINBALL.MID */
	track1 = load_track("PINBALL");

	ESP_LOGI("sc_midi", "music %s", track1 ? "ready" : "unavailable");
	return track1 != nullptr ? 1 : 0;
}

void midi::music_shutdown()
{
	music_stop();

	for (auto track : LoadedTracks)
		Mix_FreeMusic(track);
	LoadedTracks.clear();
	track1 = track2 = track3 = nullptr;
	active_track = MidiTracks::None;
}

void midi::SetVolume(int volume)
{
	Volume = volume;
	Mix_VolumeMusic(volume);
}

Mix_Music* midi::load_track(std::string fileName)
{
	if (!MixOpen || pb::quickFlag)
		return nullptr;

	auto audio = load_track_sub(fileName, true);
	if (!audio)
		audio = load_track_sub(fileName, false);
	if (!audio)
		return nullptr;

	LoadedTracks.push_back(audio);
	return audio;
}

Mix_Music* midi::load_track_sub(std::string fileName, bool isMidi)
{
	/* Only SMF is supported; Full Tilt's .MDS needs the RIFF unwrapper. */
	if (!isMidi)
		return nullptr;

	fileName += ".MID";
	for (int i = 0; i < 2; i++)
	{
		if (i == 1)
			std::transform(fileName.begin(), fileName.end(), fileName.begin(),
			               [](unsigned char c) { return (char)std::tolower(c); });

		auto filePath = pb::make_path_name(fileName);
		int handle = sc_synth_load(filePath.c_str(), 48000);
		if (handle >= 0)
			return sc_mix_music_from_id(handle);
	}
	return nullptr;
}

bool midi::play_track(MidiTracks track, bool replay)
{
	auto song = TrackToMidi(track);
	if (!song || (!replay && active_track == track))
		return false;

	StopPlayback();

	if (!IsPlaying)
	{
		NextTrack = track;
		return false;
	}

	if (Mix_PlayMusic(song, -1))
	{
		active_track = MidiTracks::None;
		return false;
	}

	SetVolume(Volume);
	active_track = track;
	return true;
}

MidiTracks midi::get_active_track()
{
	return IsPlaying ? active_track : NextTrack;
}

Mix_Music* midi::TrackToMidi(MidiTracks track)
{
	switch (track)
	{
	case MidiTracks::Track1: return track1;
	case MidiTracks::Track2: return track2;
	case MidiTracks::Track3: return track3;
	default: return nullptr;
	}
}

std::vector<uint8_t>* midi::MdsToMidi(std::string file)
{
	(void)file;
	return nullptr;
}
