//
// Created by Administrator on 2026/10/26.
//

#include "FFPlayer.h"

FFPlayer::FFPlayer() {
//    avformat_network_init();

    std::ostringstream logOs;
    logOs<<"create instance";
    LOGD("%s",logOs.str().c_str());
}

FFPlayer::~FFPlayer() {
    SafeDelete(ctx);
    std::ostringstream logOs;
    logOs<<"free instance";
    LOGD("%s",logOs.str().c_str());
}

int FFPlayer::getState() {
    std::ostringstream logOs;
    logOs<<"getState";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::setDataSource(string source) {
    if (!ctx)
        SafeDelete(ctx);
    ctx = new FFContext(source);
    std::ostringstream logOs;
    ctx->sourceReader = new SourceReader(ctx);

    logOs<<"setDataSource"<<source;
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::start() {
    std::ostringstream logOs;
    logOs<<"start";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::prepare_async() {
    std::ostringstream logOs;
    if (!ctx) {
        logOs<<"err: ctx == null";
        LOGD("%s",logOs.str().c_str());
        return -1;
    }

    logOs<<"prepare_async";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::reset() {
    std::ostringstream logOs;
    logOs<<"reset";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::seek(long pos) {
    std::ostringstream logOs;
    logOs<<"seek->"<<pos;
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::getPosition() {
    std::ostringstream logOs;
    logOs<<"getPosition->";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::stop() {
    std::ostringstream logOs;
    logOs<<"stop->";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::pause() {
    std::ostringstream logOs;
    logOs<<"pause->";
    LOGD("%s",logOs.str().c_str());
    return 0;
}

int FFPlayer::setSurface(ANativeWindow *native_window) {
    std::ostringstream logOs;
    logOs<<"setSurface->"<<native_window;
    if (native_window == ctx->native_window) {
        if (!native_window) {
            logOs<<"native_window is null reset";
        }
        return 1;
    }
    LOGD("%s",logOs.str().c_str());
    return 0;
}

void FFPlayer::onEvent(ISourceReaderEvent::EventType type) {
    switch (type) {
        CREATED:{
            ctx->audioThread = new AudioThread(ctx);
            ctx->videoThread = new VideoThread(ctx);
            ctx->subtitleThread = new SubtitleThread(ctx);
            break;
        };
        STOPPED:{
            if (ctx.)
            break;
        };
        default:
            break;
    }

}
