//
// Created by Administrator on 2026/11/4.
//

#include "SourceReader.h"

SourceReader::SourceReader(FFContext *ctx,ISourceReaderEvent *ievent) :
        XThread("SourceReader", 50, TIMER),
        ctx(ctx),
        eventObs(ievent) {
    std::ostringstream logOs;
    logOs << "SourceReader::SourceReader";
    ffConfig = FFConfig::Instant();
    if (ctx->sourceReader) {
        logOs<<"ctx->sourceReader != null";
    }
    ctx->sourceReader = this;
    LOGD("%s", logOs.str().c_str());

}

SourceReader::~SourceReader() {

}

void SourceReader::onCreate() {
    XThread::onCreate();
    std::ostringstream logOs;
    logOs << "SourceReader::onCreate";
    ctx->st_index.fill(-1);
    pkt = av_packet_alloc();
    if (!pkt) {
        logOs << "Could not allocate packet.";
    }
    ctx->ic = avformat_alloc_context();
    if (!ctx->ic) {
        logOs << "Could not allocate context.";

    }
    ctx->ic->interrupt_callback.callback = decode_interrupt_cb;
    ctx->ic->interrupt_callback.opaque = ctx;
    ctx->ic->flags |= AVFMT_FLAG_GENPTS;

    err = avformat_open_input(&ctx->ic, ctx->mURI.c_str(), ctx->iformat, &ffConfig->format_opts);
    if (err < 0) {
        logOs << "err:avformat_open_input" << err;
        ret = -1;
    }
    //todo check avoptions


    //setup_find_stream_info_opts
    int orig_nb_streams = ctx->ic->nb_streams;
    if (!ctx->ic->nb_streams) {
        logOs << "Error setting up avformat_find_stream_info() options";
    }

    AVDictionary **opts = static_cast<AVDictionary **>(av_calloc(ctx->ic->nb_streams,
                                                                 sizeof(AVDictionary *)));
    if (!opts) {
        logOs << "Error av_calloc AVDictionary";
    }
    err = avformat_find_stream_info(ctx->ic, opts);
    if (err < 0) {
        logOs << "Error could not find codec parameters";
    }
    for (int i = 0; i < orig_nb_streams; ++i) {
        av_dict_free(&opts[i]);
    }
    ctx->realtime = ffConfig->is_realtime(ctx->ic);
    av_dump_format(ctx->ic, 0, ctx->mURI.c_str(), 0);
    for (int i = 0; i < ctx->ic->nb_streams; ++i) {
        AVStream *st = ctx->ic->streams[i];
        AVMediaType type = st->codecpar->codec_type;
        if (type >= 0 && ffConfig->wanted_stream_spec[type] && ctx->st_index[type] == -1) {
            if (avformat_match_stream_specifier(ctx->ic, st, ffConfig->wanted_stream_spec[type]) >
                0) {
                ctx->st_index[type] = i;
            }
        }
        st->event_flags &= ~AVSTREAM_EVENT_FLAG_METADATA_UPDATED;
    }
    ctx->ic->event_flags &= ~AVSTREAM_EVENT_FLAG_METADATA_UPDATED;
    for (int i = 0; i < AVMEDIA_TYPE_NB; ++i) {
        if (ffConfig->wanted_stream_spec[i] && ctx->st_index[i] == -1) {
            logOs << "Stream specifier %s does not match any %s stream " << "wanted_stream_spec"
                  << i << "=" << ffConfig->wanted_stream_spec[i];
            ctx->st_index[i] = INT_MAX;
        }
    }

    ctx->st_index[AVMEDIA_TYPE_VIDEO] = av_find_best_stream(ctx->ic, AVMEDIA_TYPE_VIDEO,
                                                       ctx->st_index[AVMEDIA_TYPE_VIDEO], -1, NULL, 0);
    ctx->st_index[AVMEDIA_TYPE_AUDIO] =
            av_find_best_stream(ctx->ic, AVMEDIA_TYPE_AUDIO,
                                ctx->st_index[AVMEDIA_TYPE_AUDIO],
                                ctx->st_index[AVMEDIA_TYPE_VIDEO],
                                NULL, 0);
    ctx->st_index[AVMEDIA_TYPE_SUBTITLE] =
            av_find_best_stream(ctx->ic, AVMEDIA_TYPE_SUBTITLE,
                                ctx->st_index[AVMEDIA_TYPE_SUBTITLE],
                                (ctx->st_index[AVMEDIA_TYPE_AUDIO] >= 0 ?
                                 ctx->st_index[AVMEDIA_TYPE_AUDIO] :
                                 ctx->st_index[AVMEDIA_TYPE_VIDEO]),
                                NULL, 0);
    ctx->notifyEventUpdate(FFSOURCEREADY);

    LOGD("%s", logOs.str().c_str());
}

void SourceReader::onThreadRun(uint32_t now) {

}

void SourceReader::onStop() {
    XThread::onStop();
}

int SourceReader::decode_interrupt_cb(void *ctx) {
    std::ostringstream logOs;
    logOs << "SourceReader::decode_interrupt_cb";
    LOGD("%s", logOs.str().c_str());

}
