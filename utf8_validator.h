
#pragma once
#include <stddef.h>
#include <stdint.h>

static bool validUtf8(const char* text,size_t n) {
    if(!text || !n || n>2048)
        return false;

    const unsigned char* s=
        (const unsigned char*)text;

    size_t i=0;

    while(i<n) {
        unsigned c=s[i++];
        unsigned need=0;
        uint32_t cp=0;
        uint32_t minimum=0;

        if(c==0) return false;

        if(c<=0x7f) continue;

        if(c>=0xc2 && c<=0xdf) {
            need=1;
            cp=c&0x1f;
            minimum=0x80;
        } else if(c>=0xe0 && c<=0xef) {
            need=2;
            cp=c&0x0f;
            minimum=0x800;
        } else if(c>=0xf0 && c<=0xf4) {
            need=3;
            cp=c&0x07;
            minimum=0x10000;
        } else {
            return false;
        }

        if(need>n-i) return false;

        for(unsigned j=0;j<need;j++) {
            unsigned b=s[i++];
            if((b&0xc0)!=0x80)
                return false;
            cp=(cp<<6)|(b&0x3f);
        }

        if(cp<minimum || cp>0x10ffff ||
           (cp>=0xd800 && cp<=0xdfff))
            return false;
    }

    return true;
}
