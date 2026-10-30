#include "../FZSZ-IMP/LineFraming.h"
#include <assert.h>
#include <string>
#include <vector>
#include <stdio.h>
int main() {
    char bytes[17]{}; size_t length=0; bool overflow=false; std::vector<std::string> frames;
    auto feed=[&](const std::string& input){for(uint8_t byte:input)if(fbox::feedLine(byte,bytes,16,length,overflow))frames.emplace_back(bytes);};
    feed("{\"name\":\""); feed("家\"}\n"); assert(frames.size()==1&&frames[0]=="{\"name\":\"家\"}");
    feed(std::string(17,'x')+"{}\n");assert(frames.size()==1);
    feed("{}\n\n{}\n");assert(frames.size()==3);
    feed(std::string(16,'x')+"\n");assert(frames.back().size()==16);
    puts("Firmware line framing tests passed");
}
