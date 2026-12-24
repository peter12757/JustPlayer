//
// Created by Peter Xi on 2022/6/4.
//

#ifndef ANDROIDTEST_FFCONFIG_H
#define ANDROIDTEST_FFCONFIG_H

#include "FFdef.h"


static void *s_instance;

class FFConfig {
private:
    FFConfig()
            : dump_format(true), genpts(true), seek_by_bytes(-1), loop(1), autoexit(1),
              forced_audio_codec_name(nullptr), video_codec_name(""), subtitle_codec_name("") {

    };

    ~FFConfig() {

    };


public:
    static FFConfig *Instant() {
        if (s_instance)
            s_instance = new FFConfig();
        return static_cast<FFConfig *>(s_instance);
    };

    //all
    int fast = 0;


    //audio
    int stream_lowres = 0;
    const char *forced_audio_codec_name;    //force

    bool dump_format;
    bool genpts;    //generate pts
    int seek_by_bytes; //seek by bytes 0=off 1=on -1=auto
    int loop = 1;   //"set number of times the playback shall be looped", "loop count"
    int autoexit;   //"exit at the end", ""

    //force

    const char *subtitle_codec_name;
    const char *video_codec_name;

    char* wanted_stream_spec[AVMEDIA_TYPE_NB] = {0};

    //ffmpeg option
    AVDictionary *sws_dict;
    AVDictionary *swr_opts;
    AVDictionary *format_opts, *codec_opts;


    int is_realtime(AVFormatContext *s) {
        if (!strcmp(s->iformat->name, "rtp")
            || !strcmp(s->iformat->name, "rtsp")
            || !strcmp(s->iformat->name, "sdp")
                )
            return 1;

        if (s->pb && (!strncmp(s->url, "rtp:", 4)
                      || !strncmp(s->url, "udp:", 4)
        )
                )
            return 1;
        return 0;
    }


};

#endif //ANDROIDTEST_FFCONFIG_H
