# Generates the clips the tests play and transcode, with the FFmpeg CLI of
# the FFmpeg build the project links. Run by the build:
#   cmake -DFFMPEG=<ffmpeg.exe> -DOUT_DIR=<dir> -P generate_test_media.cmake
# Every clip is synthetic (lavfi), small and deterministic.
cmake_minimum_required(VERSION 3.20)

if(NOT FFMPEG OR NOT OUT_DIR)
  message(FATAL_ERROR "usage: cmake -DFFMPEG=<ffmpeg> -DOUT_DIR=<dir> -P generate_test_media.cmake")
endif()
file(MAKE_DIRECTORY "${OUT_DIR}")

function(run_ffmpeg)
  execute_process(
    COMMAND "${FFMPEG}" -hide_banner -loglevel error -y ${ARGN}
    RESULT_VARIABLE rc
    ERROR_VARIABLE err
  )
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "ffmpeg failed (${rc}): ${err}\narguments: ${ARGN}")
  endif()
endfunction()

# <out>: <seconds> of a moving test pattern plus a sine tone.
function(make_clip out seconds size rate tone sample_rate channels)
  run_ffmpeg(
    -f lavfi -i "testsrc2=size=${size}:rate=${rate}:duration=${seconds}"
    -f lavfi -i "sine=frequency=${tone}:sample_rate=${sample_rate}:duration=${seconds}"
    -c:v libx264 -preset veryfast -pix_fmt yuv420p -g 50 -bf 3
    -c:a aac -b:a 96k -ac ${channels}
    ${ARGN} "${out}"
  )
endfunction()

# <out>: a solid 0x3366CC frame encoded as BT.709 in the given range (tv|pc).
function(make_color_clip out range)
  run_ffmpeg(
    -f lavfi -i "color=c=0x3366CC:size=320x240:rate=25:duration=3"
    -vf "format=rgb24,scale=out_color_matrix=bt709:out_range=${range},format=yuv420p"
    -c:v libx264 -preset veryfast -crf 12
    -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range ${range}
    "${out}"
  )
endfunction()

function(concat out)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E cat ${ARGN} OUTPUT_FILE "${out}" RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "concatenating ${ARGN} failed")
  endif()
endfunction()

set(D "${OUT_DIR}")

# Main clip: H.264 with B-frames + 44.1 kHz AAC.
make_clip("${D}/h264_aac_25fps.mp4" 6 640x360 25 440 44100 2)
run_ffmpeg(-i "${D}/h264_aac_25fps.mp4" -map 0:a -c copy "${D}/audio_only.m4a")
run_ffmpeg(-i "${D}/h264_aac_25fps.mp4" -map 0:a -map 0:v -c copy "${D}/audio_first.mp4")
# Retain the track header and SEI, but remove all coded slices. Setup can
# succeed, so this exercises a runtime failure rather than a failed Start.
run_ffmpeg(-i "${D}/h264_aac_25fps.mp4" -map 0:v -c copy
  -bsf:v "filter_units=remove_types=1|5" "${D}/no_pictures.mp4")

# Leave more than two packet queues of one stream on either side of the
# shorter stream. Do not pad the gap with duplicated video frames.
function(make_sparse_clip out video_start video_length audio_start audio_length)
  run_ffmpeg(
    -itsoffset ${video_start} -f lavfi -i "testsrc2=s=160x90:r=25:d=${video_length}"
    -itsoffset ${audio_start} -f lavfi -i "sine=r=48000:d=${audio_length}"
    -fps_mode passthrough -c:v libx264 -preset ultrafast -c:a aac "${D}/${out}.mp4"
  )
endfunction()
make_sparse_clip(video_early 0 3 0 19)
make_sparse_clip(video_late 16 3 0 19)
make_sparse_clip(audio_early 0 30 0 2)
make_sparse_clip(audio_late 0 30 28 2)

# 120 frames at 60 Hz, then 30 frames at 15 Hz. Keep the original PTS.
run_ffmpeg(
  -f lavfi -i "testsrc2=s=160x90:r=60:d=4"
  -vf "select='if(lt(t,2),1,not(mod(n,4)))',setsar=4/3"
  -fps_mode vfr -c:v libx264 -preset ultrafast -bf 0 "${D}/variable_rate.mp4"
)
run_ffmpeg(-f lavfi -i "testsrc2=s=160x90:r=60:d=4"
  -c:v libx264 -preset ultrafast -bf 0 "${D}/untimed.h264")

# Remove samples without closing up the timeline. The second clip has a
# deliberately huge timestamp gap but contains only one second of samples.
run_ffmpeg(
  -f lavfi -i "testsrc2=s=160x90:r=25:d=5" -f lavfi -i "sine=r=48000:d=5"
  -af "aselect='not(between(t,1,2))'" -c:v libx264 -preset ultrafast -c:a aac "${D}/audio_gap.mp4"
)
run_ffmpeg(-f lavfi -i "sine=r=48000:d=1" -af "asetpts='PTS+gte(T,0.25)*36000/TB'"
  -c:a pcm_s16le "${D}/large_audio_gap.mkv")

# Long enough to cancel a transcode half-way.
make_clip("${D}/long_30s.mp4" 30 640x360 25 440 44100 2)
# The same with its index at the end, which a truncated copy loses, and at
# the start, where it describes the missing part, too.
run_ffmpeg(-i "${D}/long_30s.mp4" -c copy "${D}/index_at_end.mkv")
run_ffmpeg(-i "${D}/long_30s.mp4" -c copy -movflags +faststart "${D}/index_at_start.mp4")
# Only the first picture is a keyframe (the later options win).
make_clip("${D}/one_keyframe_20s.mp4" 20 1280x720 25 440 44100 2 -g 9999 -keyint_min 9999 -sc_threshold 0)
# Frames that last 0.5 s.
make_clip("${D}/h264_aac_2fps.mp4" 6 320x240 2 440 44100 2)
# Transport stream whose timestamps start at 10 s.
make_clip("${D}/ts_offset10.ts" 4 640x360 25 440 44100 2 -output_ts_offset 10 -f mpegts)

# Two segments that both start at the same timestamps, back to back.
make_clip("${D}/seg_a.ts" 3 640x360 25 440 44100 2 -f mpegts)
make_clip("${D}/seg_b.ts" 3 640x360 25 880 44100 2 -f mpegts)
concat("${D}/ts_discont.ts" "${D}/seg_a.ts" "${D}/seg_b.ts")

# Continuous timestamps, but the second half is 320x240 / 48 kHz mono.
make_clip("${D}/seg_c.ts" 3 640x360 25 440 44100 2 -f mpegts)
make_clip("${D}/seg_d.ts" 3 320x240 25 660 48000 1 -output_ts_offset 3 -f mpegts)
concat("${D}/ts_format_change.ts" "${D}/seg_c.ts" "${D}/seg_d.ts")

make_color_clip("${D}/color_bt709_tv.mp4" tv)
make_color_clip("${D}/color_bt709_pc.mp4" pc)
# The same colour as JPEG-style full-range BT.601 (yuvj422p).
run_ffmpeg(
  -f lavfi -i "color=c=0x3366CC:size=320x240:rate=25:duration=3"
  -vf "format=rgb24,scale=out_color_matrix=bt601:out_range=pc,format=yuvj422p"
  -c:v mjpeg -q:v 2 "${D}/color_bt601_mjpeg.avi"
)

# Other codecs and containers: 4 s each, video codec / audio codec / extras.
function(make_codec_clip out vcodec acodec)
  run_ffmpeg(
    -f lavfi -i "testsrc2=size=640x360:rate=25:duration=4"
    -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=4"
    -c:v ${vcodec} -c:a ${acodec} ${ARGN} "${out}"
  )
endfunction()

make_codec_clip("${D}/hevc_main10.mkv" libx265 aac -pix_fmt yuv420p10le -preset ultrafast
                -x265-params log-level=error)
make_codec_clip("${D}/av1.mkv" libsvtav1 aac -pix_fmt yuv420p -preset 12)
make_codec_clip("${D}/vp9_opus.webm" libvpx-vp9 libopus -deadline realtime -cpu-used 8 -b:v 1M)
make_codec_clip("${D}/mpeg2_mp2.ts" mpeg2video mp2 -b:v 2M -f mpegts)
make_codec_clip("${D}/mjpeg_pcm.avi" mjpeg pcm_s16le -pix_fmt yuvj422p -q:v 4)
# Open GOPs: keyframes are followed by frames that are shown before them.
make_codec_clip("${D}/open_gop.mp4" mpeg2video aac -b:v 2M -bf 2 -g 24)

file(REMOVE "${D}/seg_a.ts" "${D}/seg_b.ts" "${D}/seg_c.ts" "${D}/seg_d.ts")
file(WRITE "${D}/media.stamp" "generated\n")
