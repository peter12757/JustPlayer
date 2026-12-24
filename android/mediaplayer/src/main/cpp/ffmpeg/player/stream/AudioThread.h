//
// Created by Administrator on 2026/11/6.
//

#ifndef JUSTPLAYER_AUDIOTHREAD_H
#define JUSTPLAYER_AUDIOTHREAD_H


#include "data/FFContext.h"
#include "thread/XThread.h"
#include "config/FFConfig.h"


struct AudioState {

    AVCodecContext *avctx{};
    const AVCodec *codec{};
    const char *forced_codec_name = NULL;
    AVDictionary *opts = NULL;
    int sample_rate{};
    AVChannelLayout ch_layout = { };
    int ret = 0;

    Clock audclk{};

    FrameQueue sampq{};

    Decoder auddec{};

    int audio_stream{};


    double audio_clock{};
    int audio_clock_serial{};
    double audio_diff_cum{}; /* used for AV difference average computation */
    double audio_diff_avg_coef{};
    double audio_diff_threshold{};
    int audio_diff_avg_count{};
    AVStream *audio_st{};
    PacketQueue audioq{};
    int audio_hw_buf_size{};
    uint8_t *audio_buf{};
    uint8_t *audio_buf1{};
    unsigned int audio_buf_size{}; /* in bytes */
    unsigned int audio_buf1_size{};


    int audio_buf_index{}; /* in bytes */
    int audio_write_buf_size{};
    int audio_volume{};
    int muted{};
    struct AudioParams audio_src{};
    struct AudioParams audio_filter_src{};
    struct AudioParams audio_tgt{};
    struct SwrContext *swr_ctx{};
    int frame_drops_early{};
    int frame_drops_late{};

    int16_t sample_array[SAMPLE_ARRAY_SIZE]{};
    int sample_array_index{};
    int last_i_start{};

    AVTXContext *rdft{};
    av_tx_fn rdft_fn{};
    int rdft_bits{};
    float *real_data{};
    AVComplexFloat *rdft_data{};
    int xpos{};
    double last_vis_time{};

    double frame_timer{};
    double frame_last_returned_time{};
    double frame_last_filter_delay{};
    int eof{};

    int vfilter_idx{};

    AVFilterContext *in_audio_filter{};   // the first filter in the audio chain
    AVFilterContext *out_audio_filter{};  // the last filter in the audio chain
    AVFilterGraph *agraph{};              // audio filter graph

    int last_audio_stream=-1;

};

class AudioThread :XThread{

public:
    FFContext *ctx;
    AudioState *audioState;



    AudioThread(FFContext *pContext);
    virtual ~AudioThread();

    //thread
    void onCreate();
    virtual void onThreadRun(uint32_t now);
    void onStop();

    void stopThread();
    void startThread();
    void wakeUp();
    void resetInterval(uint32_t interval);
    bool isQuit() const;
    void resetWakeUpEvent();
    void setMode(ThreadMode mode);

};


#endif //JUSTPLAYER_AUDIOTHREAD_H
