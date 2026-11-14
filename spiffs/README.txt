SPIFFS game data - mount point /spiffs
======================================

Put the Space Cadet game data here, then rebuild+flash so the
"storage" partition image is regenerated (8 MB, see ../partitions.csv).

Supported data sets (probed in this order, upper/lower case):

  PINBALL.DAT   3DPB data (message font PB_MSGFT.bin is linked into the
                firmware and injected at load time)
  CADET.DAT     Full Tilt! data (600x416 table, pbmsg_ft inside)
  DEMO.DAT      demo data

Sounds (PCM WAV, 8/16-bit, any rate; mixed to 48 kHz stereo):

  sound/SOUND*.WAV     for PINBALL.DAT (3DPB)
  SOUND/*.WAV          for CADET.DAT (Full Tilt)

WAV files may live in any subfolder; they are matched by base name.
SPIFFS limits object names to 32 characters INCLUDING the folder, so
keep folder names short.

Optional music (not played yet): PINBALL.MID, PINBALL2.MID

The data itself is proprietary Microsoft/Cinematronics content and is
NOT part of this repository - supply your own copy.

Files here are packed by `spiffs_create_partition_image` at build time
into build/storage.bin (16 MB partition, see ../partitions.csv).
