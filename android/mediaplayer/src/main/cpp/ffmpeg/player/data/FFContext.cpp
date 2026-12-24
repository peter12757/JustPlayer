//
// Created by Administrator on 2026/10/27.
//

#include "FFContext.h"


FFContext::FFContext(string uri):
mURI(uri){
    meta = new MediaMeta();

    file_iformat = av_find_input_format(mURI.c_str());
    eof =0;


}

FFContext::~FFContext() {
    SafeDelete(meta);
}

void FFContext::notifyEventUpdate(FFEventType msgType) {

}


