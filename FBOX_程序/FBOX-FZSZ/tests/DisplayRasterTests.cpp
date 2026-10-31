// 直接运行固件渲染器和原生字模：验证裁切、等宽布局、增量圆环，并输出像素预览。
#include <stdint.h>
#define PROGMEM
#include <gfxfont.h>
#include "../FZSZ-IMP/Orbitron_Bold_40.h"
#include "../FZSZ-IMP/Orbitron_Bold_20.h"
#include "../FZSZ-IMP/Orbitron_Bold_16.h"
#include "../FZSZ-IMP/Orbitron_Bold_10.h"
#include "../FZSZ-IMP/DisplayRaster.h"
#include <assert.h>
#include <stdio.h>
#include <vector>

static int litPixels(const fbox::Surface& s) {
  int n = 0; for (int i=0; i<s.width*s.height; ++i) if (s.pixels[i]) ++n; return n;
}
static int glyphPixels(const GFXfont& f, const char* text) {
  int n = 0;
  for (; *text; ++text) {
    const auto& g = f.glyph[(unsigned char)*text-f.first];
    for (int i=0; i<g.width*g.height; ++i)
      if (f.bitmap[g.bitmapOffset+i/8] & (0x80U>>(i%8))) ++n;
  }
  return n;
}
static void copyTile(fbox::Surface& dst, const fbox::Surface& src, int x, int y) {
  for(int yy=0; yy<src.height; ++yy) for(int xx=0; xx<src.width; ++xx)
    dst.put(x+xx,y+yy,src.pixels[yy*src.width+xx]);
}
static void ppm(const char* path, const fbox::Surface& s) {
  FILE* f=nullptr; assert(fopen_s(&f,path,"wb")==0);
  fprintf(f,"P6\n%d %d\n255\n",s.width,s.height);
  for(int i=0;i<s.width*s.height;++i) {
    const uint16_t c=s.pixels[i];
    const unsigned char rgb[3]={(unsigned char)(((c>>11)&31)*255/31),
      (unsigned char)(((c>>5)&63)*255/63),(unsigned char)((c&31)*255/31)};
    fwrite(rgb,1,3,f);
  }
  fclose(f);
}
int main(int argc,char**argv) {
  assert(argc==2);
  std::vector<uint16_t> storage(240*50);
  fbox::Surface tile{storage.data(),240,50};
  const char* times[]={"00:00:00","11:11:11","12:38:20","20:08:59","23:59:59"};
  for(const char* value:times) {
    tile.clear();fbox::timeText(tile,Orbitron_Bold_40,value,42,0x07FF);
    assert(!tile.clipped && litPixels(tile)==glyphPixels(Orbitron_Bold_40,value));
    assert(fbox::timeWidth(value)==220);
  }
  // 每种数字都必须完整出现在各个固定数字格中。
  for(char digit='0';digit<='9';++digit) {
    char value[]={digit,digit,':',digit,digit,':',digit,digit,0};
    tile.clear();fbox::timeText(tile,Orbitron_Bold_40,value,42,0xFFFF);
    assert(!tile.clipped && litPixels(tile)==glyphPixels(Orbitron_Bold_40,value));
  }
  tile.width=118;tile.height=38;
  for(const char* value:{"0%","66%","72%","100%","--%"}) {
    tile.clear();fbox::centered(tile,Orbitron_Bold_20,value,23,0xFFFF);
    assert(!tile.clipped && litPixels(tile)==glyphPixels(Orbitron_Bold_20,value));
  }
  for(const char* value:{"400","632","1000","5000"}) {
    tile.clear();fbox::valueUnit(tile,Orbitron_Bold_16,value,Orbitron_Bold_10,"ppm",5,23,0xFFFF);
    assert(!tile.clipped && litPixels(tile)==glyphPixels(Orbitron_Bold_16,value)+glyphPixels(Orbitron_Bold_10,"ppm"));
  }
  for(const char* value:{"-40.0","0.0","34.7","85.0","125.0","--.-"}) {
    tile.clear();fbox::temperature(tile,Orbitron_Bold_20,value,21);
    assert(!tile.clipped);
  }
  tile.width=192;tile.height=48;
  for(const char* value:{"180:00","100:00","99:59","04:48","00:00"}) {
    tile.clear();fbox::timeText(tile,Orbitron_Bold_40,value,40,0xFFFF);
    assert(!tile.clipped && litPixels(tile)==glyphPixels(Orbitron_Bold_40,value));
  }
  // 增量脏块渲染必须逐像素等于从零绘制；不允许残留、越过圆盘或擦掉外圈。
  std::vector<uint16_t> incremental(240*240),expected(240*240);
  fbox::Surface actual{incremental.data(),240,240},full{expected.data(),240,240};
  float previous=-1;
  for(float progress:{0.0f,0.0001f,0.004f,0.04f,0.25f,0.501f,0.999f,1.0f,0.0f}) {
    fbox::Surface block{storage.data(),8,8};
    for(int y=8;y<232;y+=8)for(int x=8;x<232;x+=8)
      if(fbox::dialTileDirty(x,y,previous,progress)) {
        fbox::dialRegion(block,x,y,progress);copyTile(actual,block,x,y);
      }
    fbox::dialRegion(full,0,0,progress);
    for(int y=0;y<240;++y) for(int x=0;x<240;++x)
      assert(full.pixels[y*240+x] == fbox::dialPixelReference(x,y,progress));
    assert(incremental==expected);
    for(int y=0;y<240;++y)for(int x=0;x<240;++x) {
      const float r=sqrtf(float((x-120)*(x-120)+(y-120)*(y-120)));
      if(r>=111.5f || (r>106.5f && r<108.5f)) assert(actual.pixels[y*240+x]==0);
      // 只有独立进度环会随进度改变，白圈与刻度不受影响。
      if(r<100.5f || r>106.5f) assert(actual.pixels[y*240+x]==fbox::dialPixel(x,y,0));
    }
    previous=progress;
  }
  assert(fbox::bounds(Orbitron_Bold_10,"12/31 23:59").width() <= 112);
  assert(fbox::dialPixel(120,10,0)==0xFFFF);
  assert(fbox::dialPixel(120,24,0)==0xFFFF);
  std::vector<uint16_t> preview(720*480);
  fbox::Surface output{preview.data(),720,480};
  for(int i=0;i<3;++i) {
    full.clear();tile.width=240;tile.height=50;tile.clear();
    fbox::timeText(tile,Orbitron_Bold_40,times[i+1],42,0x07FF);copyTile(full,tile,0,0);
    fbox::text(full,Orbitron_Bold_16,"Friday",230-fbox::bounds(Orbitron_Bold_16,"Friday").width(),80,0xFFFF);
    for(int bar=0;bar<4;++bar)for(int y=80-(4+bar*3);y<80;++y)for(int x=10+bar*5;x<13+bar*5;++x) full.put(x,y,0xFFFF);
    for(int x=0;x<240;++x){full.put(x,95,0xFFFF);full.put(x,160,0xFFFF);}
    for(int y=95;y<211;++y)full.put(120,y,0xFFFF);
    fbox::text(full,Orbitron_Bold_16,"Sunny",17,138,0xFFFF);
    fbox::text(full,Orbitron_Bold_10,"TEMP",165,115,0xFFFF);
    fbox::text(full,Orbitron_Bold_10,"HUMI",43,175,0xFFFF);
    fbox::text(full,Orbitron_Bold_10,"CO2",168,175,0xFFFF);
    tile.width=118;tile.height=38;tile.clear();
    fbox::temperature(tile,Orbitron_Bold_20,"34.7",21);copyTile(full,tile,121,119);
    tile.clear();fbox::centered(tile,Orbitron_Bold_20,i==2?"100%":"66%",23,0xFFFF);copyTile(full,tile,1,178);
    tile.clear();fbox::valueUnit(tile,Orbitron_Bold_16,i==2?"5000":"400",Orbitron_Bold_10,"ppm",5,23,0xFFFF);copyTile(full,tile,121,178);
    copyTile(output,full,i*240,0);
    const float progress=i==0?0.04f:(i==1?0.5f:1.0f);
    fbox::dialRegion(full,0,0,progress);
    for(int y=0;y<240;++y) for(int x=0;x<240;++x)
      assert(full.pixels[y*240+x] == fbox::dialPixelReference(x,y,progress));
    fbox::centered(full,Orbitron_Bold_16,i==0?"BREAK":(i==1?"FOCUS":"Timed out"),60,0xFFFF);
    tile.width=192;tile.height=48;fbox::dialRegion(tile,24,100,progress);
    fbox::timeText(tile,Orbitron_Bold_40,i==0?"04:48":(i==1?"100:00":"00:00"),40,0xFFFF);
    copyTile(full,tile,24,100);
    fbox::centered(full,Orbitron_Bold_10,i==2?"00:00":"Running",185,0xFFFF);
    fbox::text(full,Orbitron_Bold_10,"IMP49",183,232,0x8410);
    copyTile(output,full,i*240,240);
  }
  ppm(argv[1],output);
  puts("PASS: intact glyphs, fixed slots, value bounds, dial separation, exact dirty-tile equivalence; preview exported");
}
