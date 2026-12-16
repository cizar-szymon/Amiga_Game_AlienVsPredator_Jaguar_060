/* native gunzip for the cart routine $803112 (see avp_inflate.c) */
#ifndef AVP_INFLATE_H
#define AVP_INFLATE_H
#include "jag_gpu.h"
/* $7FF4 after the call = first byte after the deflate stream + AVP_GZ_INPTR (the cart's GPU code reads ahead) */
#ifndef AVP_GZ_INPTR
#define AVP_GZ_INPTR 0
#endif
int avp_gunzip(u8 *ram, const u8 *rom, u32 romsize);
extern u32 avp_gz_last_err, avp_gz_last_in;
#endif
