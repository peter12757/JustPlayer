//
// Created by Administrator on 2026/11/6.
//

#include "AudioThread.h"

AudioThread::AudioThread(FFContext *pContext):
XThread("AudioThread", 50, TIMER),
ctx(pContext){
    audioState = new AudioState();
    audioState->audio_stream = pContext->st_index[AVMEDIA_TYPE_AUDIO];
    audioState->audio_st = ctx->ic->streams[audioState->audio_stream];
}

AudioThread::~AudioThread() {
    SafeDelete(audioState);
}

void AudioThread::onCreate() {
    XThread::onCreate();
    std::ostringstream logOs;
    logOs << "AudioThread::onCreate";
    if (audioState->audio_stream<0 || audioState->audio_stream >ctx->ic->nb_streams) {
        logOs<<"audio_stream ERROR"<<audioState->audio_stream;
    }
    audioState->avctx = avcodec_alloc_context3(NULL);
    if (!audioState->avctx) {
        logOs<<"avcodec_alloc_context3 ERROR"<<audioState->audio_stream;
        ctx->notifyEventUpdate(FFERROR);
    }
    int ret = avcodec_parameters_to_context(audioState->avctx,audioState->audio_st->codecpar);
    if (ret<0) {
        logOs<<"avcodec_alloc_context3 ERROR"<<audioState->audio_stream;
        ctx->notifyEventUpdate(FFERROR);
    }
    audioState->avctx->pkt_timebase = audioState->audio_st->time_base;

    audioState->codec = avcodec_find_decoder(audioState->avctx->codec_id);
    audioState->forced_codec_name = FFConfig::Instant()->forced_audio_codec_name;
    if (audioState->forced_codec_name) {
        audioState->codec = avcodec_find_decoder_by_name(audioState->forced_codec_name);
    }
    if (!audioState->codec) {
        logOs<<"avcodec_find_decoder ERROR id:"<< audioState->avctx->codec_id<<"name:"<<audioState->forced_codec_name;
        ctx->notifyEventUpdate(FFERROR);
    }
    audioState->avctx->codec_id = audioState->codec->id;
    if (FFConfig::Instant()->stream_lowres > audioState->codec->max_lowres) {
        audioState->avctx->lowres = audioState->codec->max_lowres;
    } else {
        audioState->avctx->lowres = FFConfig::Instant()->stream_lowres;
    }
    if (FFConfig::Instant()->fast >0){
        audioState->avctx->flags2 |= AV_CODEC_FLAG2_FAST;
    }
    //codec_opts???
    if (ret = avcodec_open2(audioState->avctx,audioState->codec,&audioState->opts)) {
        logOs<<"avcodec_open2 ERROR id:"<< ret;
        ctx->notifyEventUpdate(FFERROR);
    }
    ctx->eof = 0;
    ctx->ic->streams[ctx->audio_stream]->discard = AVDISCARD_DEFAULT;
    AVFilterContext *sink;
    ctx->audio_filter_src.freq = audioState->sample_rate;
    ret = av_channel_layout_copy(&ctx->audio_filter_src.)



    LOGD("%s", logOs.str().c_str());
}

void AudioThread::onThreadRun(uint32_t now) {

}

void AudioThread::onStop() {
    XThread::onStop();
}
