/* Generates small, non-exploit SGI and MPO fixtures used by replacement-reader regressions. */
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }
static void put32(uint8_t *p, uint32_t v)
{
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16); p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v;
}
static bool save(const char *path, const uint8_t *p, size_t size)
{
    FILE *f = fopen(path, "wb");
    bool okay = false;
    if (f) { okay = fwrite(p, 1, size, f) == size; if (fclose(f)) okay = false; }
    return okay;
}
static uint16_t value(size_t c, size_t x, size_t y)
{
    static const uint16_t base[] = { 0x0800, 0x2800, 0x5000, 0xffff };
    return (uint16_t)(base[c] + x * 0x1900 + y * 0x0d00);
}
static bool sgi(const char *path, bool rle, bool sixteen)
{
    const size_t w=4,h=3,z=4,b= sixteen?2:1, rows=h*z;
    size_t rowEncoded = sixteen ? 2+w*2+2 : 1+w+1;
    size_t size = rle ? 512+rows*8+rows*rowEncoded : 512+w*h*z*b;
    uint8_t *p = calloc(1,size); if(!p) return false;
    put16(p,474); p[2]=rle; p[3]=(uint8_t)b; put16(p+4,3); put16(p+6,w);put16(p+8,h);put16(p+10,z);
    put32(p+16,sixteen?65535:255); memcpy(p+24,"ImageIO Plus SGI fixture",24);
    size_t at = rle ? 512+rows*8 : 512;
    for(size_t c=0;c<z;c++) for(size_t y=0;y<h;y++) {
        size_t row=c*h+y;
        if(rle){put32(p+512+row*4,(uint32_t)at);put32(p+512+rows*4+row*4,(uint32_t)rowEncoded);}
        if(rle && !sixteen) p[at++]=(uint8_t)(0x80|w);
        if(rle && sixteen){put16(p+at,0x80|w);at+=2;}
        for(size_t x=0;x<w;x++){
            uint16_t v=value(c,x,y);
            if(sixteen){put16(p+at,v);at+=2;}else p[at++]=(uint8_t)(v>>8);
        }
        if(rle){if(sixteen){put16(p+at,0);at+=2;}else p[at++]=0;}
    }
    bool okay=at==size&&save(path,p,size);free(p);return okay;
}
static uint8_t *load(const char *path,size_t *size)
{
    struct stat st; if(stat(path,&st)||st.st_size<4)return NULL;
    FILE *f=fopen(path,"rb");uint8_t *p=f?malloc((size_t)st.st_size):NULL;
    if(!p||fread(p,1,(size_t)st.st_size,f)!=(size_t)st.st_size){if(f)fclose(f);free(p);return NULL;}
    fclose(f);*size=(size_t)st.st_size;return p;
}
static bool mpo(const char *path,const char *one,const char *two)
{
    size_t aSize,bSize;uint8_t *a=load(one,&aSize),*b=load(two,&bSize);
    if(!a||!b||a[0]!=0xff||a[1]!=0xd8||b[0]!=0xff||b[1]!=0xd8){free(a);free(b);return false;}
    size_t insert=2;
    while(insert+4<=aSize&&a[insert]==0xff&&(a[insert+1]==0xe0||a[insert+1]==0xe1)){
        size_t n=get16(a+insert+2);if(n<2||n>aSize-insert-2)break;insert+=n+2;
    }
    const size_t tiffSize=82,payload=4+tiffSize,segment=payload+4,firstSize=aSize+segment,total=firstSize+bSize;
    uint8_t *out=malloc(total),*m=out+insert;if(!out){free(a);free(b);return false;}
    memcpy(out,a,insert);m[0]=0xff;m[1]=0xe2;put16(m+2,(uint32_t)payload+2);memcpy(m+4,"MPF\0",4);
    uint8_t *t=m+8;memcpy(t,"MM",2);put16(t+2,42);put32(t+4,8);put16(t+8,3);
    put16(t+10,0xb000);put16(t+12,7);put32(t+14,4);memcpy(t+18,"0100",4);
    put16(t+22,0xb001);put16(t+24,4);put32(t+26,1);put32(t+30,2);
    put16(t+34,0xb002);put16(t+36,7);put32(t+38,32);put32(t+42,50);put32(t+46,0);
    uint8_t *e=t+50;put32(e,0x020000);put32(e+4,(uint32_t)firstSize);put32(e+8,0);
    put32(e+16,0);put32(e+20,(uint32_t)bSize);put32(e+24,(uint32_t)(firstSize-insert-8));
    memcpy(out+insert+segment,a+insert,aSize-insert);memcpy(out+firstSize,b,bSize);
    bool okay=save(path,out,total);free(out);free(a);free(b);return okay;
}
static bool jpegDimensions(const char *path,const char *input,unsigned width,unsigned height)
{
    size_t size;uint8_t *p=load(input,&size);if(!p||size<4||p[0]!=0xff||p[1]!=0xd8){free(p);return false;}
    size_t at=2;bool changed=false;
    while(at+4<=size){while(at<size&&p[at]==0xff)at++;if(at>=size)break;uint8_t marker=p[at++];
        if(marker==0xda||marker==0xd9)break;if(marker==1||(marker>=0xd0&&marker<=0xd7))continue;
        if(at+2>size)break;size_t n=((size_t)p[at]<<8)|p[at+1];if(n<2||n>size-at)break;
        if(((marker>=0xc0&&marker<=0xc3)||(marker>=0xc5&&marker<=0xc7)||(marker>=0xc9&&marker<=0xcb)||
            (marker>=0xcd&&marker<=0xcf))&&n>=8){put16(p+at+3,height);put16(p+at+5,width);changed=true;break;}
        at+=n;
    }
    bool okay=changed&&save(path,p,size);free(p);return okay;
}
static size_t psdColors(unsigned mode)
{
    if(mode==0||mode==1||mode==2||mode==8)return 1;
    if(mode==3||mode==9)return 3;
    if(mode==4)return 4;
    return 0;
}
static void psdSample(uint8_t *p,unsigned depth,size_t c,size_t x,size_t y)
{
    double v=fmod(0.12+c*0.19+x*0.17+y*0.11,1.0);
    if(depth==8)p[0]=(uint8_t)(v*255);
    else if(depth==16)put16(p,(uint16_t)(v*65535));
    else { float f=(float)v;uint32_t bits;memcpy(&bits,&f,4);put32(p,bits); }
}
static bool psd(const char *path,unsigned mode,unsigned depth,unsigned compression,bool alpha)
{
    const size_t w=4,h=3,colors=psdColors(mode),channels=colors+(alpha?1:0);
    if(!colors||!(depth==1||depth==8||depth==16||depth==32)||compression>3)return false;
    if((mode==0&&depth!=1)||(mode==2&&depth!=8)||(depth==1&&mode!=0))return false;
    size_t rowBytes=depth==1?(w+7)/8:w*(depth/8),rows=channels*h,rawSize=rows*rowBytes;
    uint8_t *raw=calloc(1,rawSize);if(!raw)return false;
    for(size_t c=0;c<channels;c++)for(size_t y=0;y<h;y++)for(size_t x=0;x<w;x++){
        uint8_t *row=raw+(c*h+y)*rowBytes;
        if(depth==1){if((x+y)&1)row[x/8]|=(uint8_t)(0x80>>(x&7));}
        else psdSample(row+x*(depth/8),depth,c,x,y);
    }
    size_t colorSize=mode==2?768:0,encodedSize=rawSize,tableSize=0;
    uint8_t *encoded=raw;
    if(compression==1){tableSize=rows*2;encodedSize=rows*(rowBytes+1);encoded=malloc(encodedSize);size_t at=0;
        for(size_t r=0;r<rows;r++){encoded[at++]=(uint8_t)(rowBytes-1);memcpy(encoded+at,raw+r*rowBytes,rowBytes);at+=rowBytes;}}
    if(compression>=2){uint8_t *predict=malloc(rawSize);memcpy(predict,raw,rawSize);
        if(compression==3)for(size_t r=0;r<rows;r++){uint8_t *p=predict+r*rowBytes;
            if(depth==16){for(size_t x=w;x-->1;){uint16_t a=get16(p+x*2),b=get16(p+(x-1)*2);put16(p+x*2,(uint16_t)(a-b));}}
            else if(depth==32){uint8_t *shuffle=malloc(rowBytes);if(!shuffle){free(predict);free(raw);return false;}
                for(size_t byte=0;byte<4;byte++)for(size_t x=0;x<w;x++)shuffle[byte*w+x]=p[x*4+byte];
                for(size_t i=rowBytes;i-->1;)shuffle[i]-=shuffle[i-1];memcpy(p,shuffle,rowBytes);free(shuffle);}
            else for(size_t i=rowBytes;i-->1;)p[i]-=p[i-1];}
        uLongf bound=compressBound((uLong)rawSize);encoded=malloc(bound);if(compress2(encoded,&bound,predict,(uLong)rawSize,9)!=Z_OK){free(predict);free(encoded);free(raw);return false;}free(predict);encodedSize=bound;}
    size_t size=26+4+colorSize+4+4+2+tableSize+encodedSize;
    uint8_t *out=calloc(1,size);if(!out){if(encoded!=raw)free(encoded);free(raw);return false;}
    memcpy(out,"8BPS",4);put16(out+4,1);put16(out+12,(uint32_t)channels);put32(out+14,h);put32(out+18,w);put16(out+22,depth);put16(out+24,mode);
    size_t at=26;put32(out+at,(uint32_t)colorSize);at+=4;
    if(colorSize){for(size_t i=0;i<256;i++){out[at+i]=(uint8_t)i;out[at+256+i]=(uint8_t)(255-i);out[at+512+i]=(uint8_t)(i/2);}at+=colorSize;}
    put32(out+at,0);at+=4;put32(out+at,0);at+=4;put16(out+at,compression);at+=2;
    if(compression==1){for(size_t r=0;r<rows;r++)put16(out+at+r*2,(uint32_t)rowBytes+1);at+=tableSize;}
    memcpy(out+at,encoded,encodedSize);at+=encodedSize;
    bool okay=at==size&&save(path,out,size);free(out);if(encoded!=raw)free(encoded);free(raw);return okay;
}
int main(int argc,char **argv)
{
    if(argc==5&&!strcmp(argv[1],"sgi"))
        return sgi(argv[2],atoi(argv[3])!=0,atoi(argv[4])!=0)?0:1;
    if(argc==5&&!strcmp(argv[1],"mpo"))
        return mpo(argv[2],argv[3],argv[4])?0:1;
    if(argc==7&&!strcmp(argv[1],"psd"))
        return psd(argv[2],(unsigned)atoi(argv[3]),(unsigned)atoi(argv[4]),
                   (unsigned)atoi(argv[5]),atoi(argv[6])!=0)?0:1;
    if(argc==6&&!strcmp(argv[1],"jpeg-dim"))
        return jpegDimensions(argv[2],argv[3],(unsigned)atoi(argv[4]),(unsigned)atoi(argv[5]))?0:1;
    fprintf(stderr,"usage: %s sgi OUT RLE 16bit | %s mpo OUT A.jpg B.jpg | %s psd OUT MODE DEPTH COMPRESSION ALPHA | %s jpeg-dim OUT INPUT WIDTH HEIGHT\n",argv[0],argv[0],argv[0],argv[0]);
    return 2;
}
