# SPDX-License-Identifier: GPL-3.0-or-later
execute_process(
    COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
        -f lavfi -i testsrc2=size=96x64:rate=10 -f lavfi -i sine=frequency=440:sample_rate=48000
        -vf setsar=4/3 -c:a pcm_s16le -t 2 -c:v mpeg4 -g 10 -bf 2 "${FIXTURE}"
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Could not create preview decoder fixture (${result})")
endif()
if(AUDIO_FIXTURE)
    execute_process(COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
        -i "${FIXTURE}" -map 0:a:0 -af "asetpts=PTS+gte(T\\,1)*0.1/TB"
        -t 2 -c:a pcm_s16le "${AUDIO_FIXTURE}" RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Could not create audio-only preview fixture (${result})")
    endif()
endif()
if(ROTATED_FIXTURE)
    execute_process(COMMAND "${FFMPEG}" -hide_banner -h full OUTPUT_VARIABLE help)
    if(help MATCHES "-display_rotation")
        execute_process(COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
            -display_rotation 90 -i "${FIXTURE}" -map 0:v -c copy "${ROTATED_FIXTURE}"
            RESULT_VARIABLE result)
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "Could not create rotated preview fixture (${result})")
        endif()
    endif()
endif()
if(COLOR_FIXTURE)
    execute_process(COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
        -f lavfi -i "nullsrc=s=32x32,geq=64:128:160,setparams=range=full:colorspace=bt709" -frames:v 1 -c:v ffv1
        -colorspace bt709 -color_range pc "${COLOR_FIXTURE}" RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Could not create tagged-color preview fixture (${result})")
    endif()
endif()
if(COVER_FIXTURE)
    execute_process(COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
        -i "${FIXTURE}" -f lavfi -i color=green:size=32x32 -map 0:a:0 -map 1:v:0
        -c:a aac -c:v mjpeg -frames:v 1 -disposition:v attached_pic "${COVER_FIXTURE}"
        RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Could not create audio fixture with cover art (${result})")
    endif()
endif()
if(HD_FIXTURE)
    # Stop must display the red opening frame after playing the blue frames.
    execute_process(COMMAND "${FFMPEG}" -nostdin -hide_banner -loglevel error -y
        -f lavfi -i "color=blue:size=1920x1080:rate=10,drawbox=color=red:t=fill:enable='eq(n,0)'"
        -t 2 -c:v mpeg4 "${HD_FIXTURE}"
        RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Could not create full HD preview fixture (${result})")
    endif()
endif()
