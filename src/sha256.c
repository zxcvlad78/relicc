#include "sha256.h"
#include <stdio.h>
#include <string.h>

typedef struct { uint32_t state[8]; uint64_t bitlen; uint8_t data[64]; size_t datalen; } RSha256;

static inline uint32_t rotr(uint32_t x, uint32_t n){ return (x>>n)|(x<<(32-n)); }
static inline uint32_t Ch(uint32_t x,uint32_t y,uint32_t z){ return (x&y) ^ (~x&z); }
static inline uint32_t Maj(uint32_t x,uint32_t y,uint32_t z){ return (x&y) ^ (x&z) ^ (y&z); }
static inline uint32_t EP0(uint32_t x){ return rotr(x,2)^rotr(x,13)^rotr(x,22); }
static inline uint32_t EP1(uint32_t x){ return rotr(x,6)^rotr(x,11)^rotr(x,25); }
static inline uint32_t SIG0(uint32_t x){ return rotr(x,7)^rotr(x,18)^(x>>3); }
static inline uint32_t SIG1(uint32_t x){ return rotr(x,17)^rotr(x,19)^(x>>10); }

static const uint32_t K256[64] = {
  0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
  0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
  0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
  0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
  0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
  0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
  0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
  0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static void rsha256_transform(RSha256 *ctx, const uint8_t data[]){
    uint32_t m[64];
    for (int i=0,j=0;i<16;i++,j+=4) m[i] = ((uint32_t)data[j]<<24)|((uint32_t)data[j+1]<<16)|((uint32_t)data[j+2]<<8)|((uint32_t)data[j+3]);
    for (int i=16;i<64;i++) m[i] = SIG1(m[i-2]) + m[i-7] + SIG0(m[i-15]) + m[i-16];
    uint32_t a=ctx->state[0],b=ctx->state[1],c=ctx->state[2],d=ctx->state[3],e=ctx->state[4],f=ctx->state[5],g=ctx->state[6],h=ctx->state[7];
    for (int i=0;i<64;i++){
        uint32_t t1 = h + EP1(e) + Ch(e,f,g) + K256[i] + m[i];
        uint32_t t2 = EP0(a) + Maj(a,b,c);
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    ctx->state[0]+=a; ctx->state[1]+=b; ctx->state[2]+=c; ctx->state[3]+=d;
    ctx->state[4]+=e; ctx->state[5]+=f; ctx->state[6]+=g; ctx->state[7]+=h;
}

static void rsha256_init(RSha256 *ctx){
    ctx->datalen=0; ctx->bitlen=0;
    ctx->state[0]=0x6a09e667u; ctx->state[1]=0xbb67ae85u; ctx->state[2]=0x3c6ef372u; ctx->state[3]=0xa54ff53au;
    ctx->state[4]=0x510e527fu; ctx->state[5]=0x9b05688cu; ctx->state[6]=0x1f83d9abu; ctx->state[7]=0x5be0cd19u;
}

static void rsha256_update(RSha256 *ctx, const uint8_t *data, size_t len){
    for (size_t i=0;i<len;i++){
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64){ rsha256_transform(ctx, ctx->data); ctx->bitlen += 512; ctx->datalen = 0; }
    }
}

static void rsha256_final(RSha256 *ctx, uint8_t hash[32]){
    size_t i = ctx->datalen;
    if (ctx->datalen < 56) { ctx->data[i++] = 0x80; while (i < 56) ctx->data[i++] = 0x00; }
    else { ctx->data[i++] = 0x80; while (i < 64) ctx->data[i++] = 0x00; rsha256_transform(ctx, ctx->data); memset(ctx->data,0,56); }
    ctx->bitlen += ctx->datalen * 8;
    ctx->data[63] = (uint8_t)(ctx->bitlen);
    ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
    ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
    ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
    ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
    ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
    ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
    ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
    rsha256_transform(ctx, ctx->data);
    for (i=0;i<4;i++){
        hash[i]      = (uint8_t)((ctx->state[0] >> (24 - i*8)) & 0xff);
        hash[i + 4]  = (uint8_t)((ctx->state[1] >> (24 - i*8)) & 0xff);
        hash[i + 8]  = (uint8_t)((ctx->state[2] >> (24 - i*8)) & 0xff);
        hash[i + 12] = (uint8_t)((ctx->state[3] >> (24 - i*8)) & 0xff);
        hash[i + 16] = (uint8_t)((ctx->state[4] >> (24 - i*8)) & 0xff);
        hash[i + 20] = (uint8_t)((ctx->state[5] >> (24 - i*8)) & 0xff);
        hash[i + 24] = (uint8_t)((ctx->state[6] >> (24 - i*8)) & 0xff);
        hash[i + 28] = (uint8_t)((ctx->state[7] >> (24 - i*8)) & 0xff);
    }
}

void relic_sha256(const unsigned char *data, size_t len, unsigned char out[32]){
    RSha256 ctx; rsha256_init(&ctx); rsha256_update(&ctx, data, len); rsha256_final(&ctx, out);
}

bool relic_is_sha256_hex(const char *s){
    if (!s) return false;
    size_t n = strlen(s);
    if (n != 64) return false;
    for (size_t i=0;i<64;i++){
        char c=s[i];
        if (!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'))) return false;
    }
    return true;
}

bool relic_sha256_file_hex(const char *path, char out_hex[65]){
    if (!path || !out_hex) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    RSha256 ctx; rsha256_init(&ctx);
    unsigned char buf[32768];
    for(;;){
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n > 0) rsha256_update(&ctx, buf, n);
        if (n < sizeof(buf)) {
            if (ferror(f)) { fclose(f); return false; }
            break;
        }
    }
    fclose(f);
    unsigned char hash[32];
    rsha256_final(&ctx, hash);
    static const char *hex = "0123456789abcdef";
    for (int i=0;i<32;i++){ out_hex[i*2]=hex[(hash[i]>>4)&0xf]; out_hex[i*2+1]=hex[hash[i]&0xf]; }
    out_hex[64]=0;
    return true;
}
