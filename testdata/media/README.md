# Media samples

Small files for the self-tests of the built-in player (`--self-test 15.media`, `src/FormatTestsMedia.cpp`).
ffmpeg wrote them from its own test pattern and a sine tone; nothing in them comes from anywhere else.

| File | Holds | Written with |
| --- | --- | --- |
| `flash_h264_aac.flv` | Flash Video, H.264 Main 64x48 (15 frames, B-frames), AAC 22050 Hz mono, 1.5 s | `ffmpeg -f lavfi -i testsrc=size=64x48:rate=10 -f lavfi -i sine=frequency=440:sample_rate=22050 -t 1.5 -c:v libx264 -profile:v main -pix_fmt yuv420p -bf 2 -g 5 -c:a aac -b:a 24k -ac 1 -f flv flash_h264_aac.flv` |
| `flash_h264_mp3.flv` | Flash Video, H.264 Main 64x48, MP3 22050 Hz mono (MPEG-2 Layer III), 1.5 s | `ffmpeg -f lavfi -i testsrc=size=64x48:rate=10 -f lavfi -i sine=frequency=440:sample_rate=22050 -t 1.5 -c:v libx264 -profile:v main -pix_fmt yuv420p -c:a libmp3lame -b:a 32k -ac 1 -f flv flash_h264_mp3.flv` |
| `flash_sorenson_mp3.flv` | Flash Video as it was before H.264: Sorenson H.263 video, MP3 sound, 1 s | `ffmpeg -f lavfi -i testsrc=size=64x48:rate=10 -f lavfi -i sine=frequency=440:sample_rate=22050 -t 1 -c:v flv -c:a libmp3lame -b:a 32k -ac 1 -f flv flash_sorenson_mp3.flv` |
