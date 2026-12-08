// Encoder NVIDIA (NVENC) via nvEncodeAPI64.dll do driver, com entrada D3D11
// (zero-copy: as texturas NV12 ficam registradas no encoder).
#include "encode/encoder.h"

#include "core/clock.h"
#include "core/log.h"

#include <nvEncodeAPI.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POOL 3

typedef NVENCSTATUS(NVENCAPI *pfn_create_instance)(NV_ENCODE_API_FUNCTION_LIST *);
typedef NVENCSTATUS(NVENCAPI *pfn_max_version)(uint32_t *);

struct encoder {
  HMODULE dll;
  NV_ENCODE_API_FUNCTION_LIST fn;
  void *enc;
  gpu_device *g;
  encoder_params p;
  NV_ENC_INITIALIZE_PARAMS init;
  NV_ENC_CONFIG cfg;
  ID3D11Texture2D *tex[POOL];
  NV_ENC_REGISTERED_PTR reg[POOL];
  NV_ENC_OUTPUT_PTR bs[POOL];
  int cur;           // slot devolvido pelo ultimo encoder_next_input
  uint8_t *out;      // copia do bitstream
  size_t out_cap;
};

static const char *nv_err(encoder *e, NVENCSTATUS st) {
  static char buf[256];
  const char *s = (e->enc && e->fn.nvEncGetLastErrorString) ? e->fn.nvEncGetLastErrorString(e->enc) : NULL;
  snprintf(buf, sizeof(buf), "NVENCSTATUS %d%s%s", st, s && *s ? ": " : "", s ? s : "");
  return buf;
}

static const GUID *preset_guid(int p) {
  static const GUID *g[] = {&NV_ENC_PRESET_P1_GUID, &NV_ENC_PRESET_P2_GUID, &NV_ENC_PRESET_P3_GUID,
                            &NV_ENC_PRESET_P4_GUID, &NV_ENC_PRESET_P5_GUID, &NV_ENC_PRESET_P6_GUID,
                            &NV_ENC_PRESET_P7_GUID};
  if (p < 1) p = 1;
  if (p > 7) p = 7;
  return g[p - 1];
}

static void apply_rate(encoder *e, int kbps) {
  NV_ENC_RC_PARAMS *rc = &e->cfg.rcParams;
  uint32_t bps = (uint32_t) kbps * 1000u;
  rc->rateControlMode = NV_ENC_PARAMS_RC_CBR;
  rc->averageBitRate = bps;
  rc->maxBitRate = bps;
  // VBV de ~1 frame: nenhum frame pode "estourar" e atrasar a rede.
  rc->vbvBufferSize = bps / (uint32_t) e->p.fps;
  rc->vbvInitialDelay = rc->vbvBufferSize;
}

void encoder_close(encoder *e) {
  if (!e) return;
  if (e->enc) {
    for (int i = 0; i < POOL; i++) {
      if (e->bs[i]) e->fn.nvEncDestroyBitstreamBuffer(e->enc, e->bs[i]);
      if (e->reg[i]) e->fn.nvEncUnregisterResource(e->enc, e->reg[i]);
    }
    e->fn.nvEncDestroyEncoder(e->enc);
  }
  for (int i = 0; i < POOL; i++) SAFE_RELEASE(e->tex[i]);
  if (e->dll) FreeLibrary(e->dll);
  free(e->out);
  free(e);
}

int encoder_open_nvenc(encoder **out, gpu_device *g, const encoder_params *p) {
  if (g->vendor_id != GPU_VENDOR_NVIDIA) {
    LOGE("O monitor esta ligado na GPU '%s', que nao e NVIDIA. O NVENC precisa de uma GPU NVIDIA "
         "(sem encoder por software, de proposito).", g->adapter_name);
    return -1;
  }
  encoder *e = calloc(1, sizeof(*e));
  e->g = g;
  e->p = *p;

  e->dll = LoadLibraryW(L"nvEncodeAPI64.dll");
  if (!e->dll) {
    LOGE("nvEncodeAPI64.dll nao encontrada: driver NVIDIA ausente ou antigo.");
    encoder_close(e);
    return -1;
  }
  pfn_max_version max_ver = (pfn_max_version) (void *) GetProcAddress(e->dll, "NvEncodeAPIGetMaxSupportedVersion");
  pfn_create_instance create = (pfn_create_instance) (void *) GetProcAddress(e->dll, "NvEncodeAPICreateInstance");
  uint32_t ver = 0;
  if (!max_ver || !create || max_ver(&ver) != NV_ENC_SUCCESS) {
    LOGE("nvEncodeAPI64.dll invalida.");
    encoder_close(e);
    return -1;
  }
  uint32_t need = (NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION;
  if (ver < need) {
    LOGE("Driver NVIDIA antigo: suporta NVENC API %u.%u, precisa de %d.%d. Atualize o driver.",
         ver >> 4, ver & 15, NVENCAPI_MAJOR_VERSION, NVENCAPI_MINOR_VERSION);
    encoder_close(e);
    return -1;
  }
  e->fn.version = NV_ENCODE_API_FUNCTION_LIST_VER;
  NVENCSTATUS st = create(&e->fn);
  if (st != NV_ENC_SUCCESS) {
    LOGE("NvEncodeAPICreateInstance: %s", nv_err(e, st));
    encoder_close(e);
    return -1;
  }

  NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS sp = {0};
  sp.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
  sp.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
  sp.device = g->dev;
  sp.apiVersion = NVENCAPI_VERSION;
  st = e->fn.nvEncOpenEncodeSessionEx(&sp, &e->enc);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncOpenEncodeSessionEx: %s (limite de sessoes do driver atingido?)", nv_err(e, st));
    e->enc = NULL;
    encoder_close(e);
    return -1;
  }

  // Parte do preset Pn + ULTRA_LOW_LATENCY e ajusta para streaming.
  NV_ENC_PRESET_CONFIG pc = {0};
  pc.version = NV_ENC_PRESET_CONFIG_VER;
  pc.presetCfg.version = NV_ENC_CONFIG_VER;
  st = e->fn.nvEncGetEncodePresetConfigEx(e->enc, NV_ENC_CODEC_H264_GUID, *preset_guid(p->preset),
                                          NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY, &pc);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncGetEncodePresetConfigEx: %s", nv_err(e, st));
    encoder_close(e);
    return -1;
  }
  e->cfg = pc.presetCfg;
  e->cfg.version = NV_ENC_CONFIG_VER;
  e->cfg.profileGUID = NV_ENC_H264_PROFILE_HIGH_GUID;
  e->cfg.gopLength = NVENC_INFINITE_GOPLENGTH;  // IDR so sob demanda
  e->cfg.frameIntervalP = 1;                    // sem B-frames
  e->cfg.rcParams.enableLookahead = 0;
  e->cfg.rcParams.zeroReorderDelay = 1;
  apply_rate(e, p->bitrate_kbps);

  NV_ENC_CONFIG_H264 *h = &e->cfg.encodeCodecConfig.h264Config;
  h->idrPeriod = NVENC_INFINITE_GOPLENGTH;
  h->repeatSPSPPS = 1;  // SPS/PPS em todo IDR: o decoder se recupera em qualquer keyframe
  h->level = NV_ENC_LEVEL_H264_42;
  h->chromaFormatIDC = 1;
  h->maxNumRefFrames = 1;
  NV_ENC_CONFIG_H264_VUI_PARAMETERS *vui = &h->h264VUIParameters;
  vui->videoSignalTypePresentFlag = 1;
  vui->videoFormat = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
  vui->videoFullRangeFlag = 0;
  vui->colourDescriptionPresentFlag = 1;
  vui->colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
  vui->transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
  vui->colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT709;

  NV_ENC_INITIALIZE_PARAMS *ip = &e->init;
  ip->version = NV_ENC_INITIALIZE_PARAMS_VER;
  ip->encodeGUID = NV_ENC_CODEC_H264_GUID;
  ip->presetGUID = *preset_guid(p->preset);
  ip->tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
  ip->encodeWidth = ip->darWidth = ip->maxEncodeWidth = p->width;
  ip->encodeHeight = ip->darHeight = ip->maxEncodeHeight = p->height;
  ip->frameRateNum = p->fps;
  ip->frameRateDen = 1;
  ip->enablePTD = 1;
  ip->enableEncodeAsync = 0;
  ip->encodeConfig = &e->cfg;
  st = e->fn.nvEncInitializeEncoder(e->enc, ip);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncInitializeEncoder: %s", nv_err(e, st));
    encoder_close(e);
    return -1;
  }

  for (int i = 0; i < POOL; i++) {
    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = p->width;
    td.Height = p->height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = ID3D11Device_CreateTexture2D(g->dev, &td, NULL, &e->tex[i]);
    if (FAILED(hr)) {
      LOGE("CreateTexture2D NV12 falhou (0x%08lx)", hr);
      encoder_close(e);
      return -1;
    }
    NV_ENC_REGISTER_RESOURCE rr = {0};
    rr.version = NV_ENC_REGISTER_RESOURCE_VER;
    rr.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
    rr.width = p->width;
    rr.height = p->height;
    rr.resourceToRegister = e->tex[i];
    rr.bufferFormat = NV_ENC_BUFFER_FORMAT_NV12;
    rr.bufferUsage = NV_ENC_INPUT_IMAGE;
    st = e->fn.nvEncRegisterResource(e->enc, &rr);
    if (st != NV_ENC_SUCCESS) {
      LOGE("nvEncRegisterResource: %s", nv_err(e, st));
      encoder_close(e);
      return -1;
    }
    e->reg[i] = rr.registeredResource;

    NV_ENC_CREATE_BITSTREAM_BUFFER cb = {0};
    cb.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
    st = e->fn.nvEncCreateBitstreamBuffer(e->enc, &cb);
    if (st != NV_ENC_SUCCESS) {
      LOGE("nvEncCreateBitstreamBuffer: %s", nv_err(e, st));
      encoder_close(e);
      return -1;
    }
    e->bs[i] = cb.bitstreamBuffer;
  }
  e->cur = POOL - 1;

  LOGI("NVENC: H.264 High %dx%d@%d, CBR %d kbps, P%d ultra-low-latency, sem B-frames, GOP infinito",
       p->width, p->height, p->fps, p->bitrate_kbps, p->preset);
  *out = e;
  return 0;
}

ID3D11Texture2D *encoder_next_input(encoder *e) {
  e->cur = (e->cur + 1) % POOL;
  return e->tex[e->cur];
}

int encoder_encode(encoder *e, int64_t timestamp_us, int force_idr, encoder_packet *pkt) {
  int i = e->cur;
  int64_t t0 = clock_us();

  NV_ENC_MAP_INPUT_RESOURCE map = {0};
  map.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
  map.registeredResource = e->reg[i];
  NVENCSTATUS st = e->fn.nvEncMapInputResource(e->enc, &map);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncMapInputResource: %s", nv_err(e, st));
    return -1;
  }

  NV_ENC_PIC_PARAMS pic = {0};
  pic.version = NV_ENC_PIC_PARAMS_VER;
  pic.inputWidth = e->p.width;
  pic.inputHeight = e->p.height;
  pic.inputBuffer = map.mappedResource;
  pic.bufferFmt = map.mappedBufferFmt;
  pic.outputBitstream = e->bs[i];
  pic.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
  pic.inputTimeStamp = (uint64_t) timestamp_us;
  if (force_idr) pic.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
  st = e->fn.nvEncEncodePicture(e->enc, &pic);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncEncodePicture: %s", nv_err(e, st));
    e->fn.nvEncUnmapInputResource(e->enc, map.mappedResource);
    return -1;
  }

  NV_ENC_LOCK_BITSTREAM lk = {0};
  lk.version = NV_ENC_LOCK_BITSTREAM_VER;
  lk.outputBitstream = e->bs[i];
  lk.doNotWait = 0;
  st = e->fn.nvEncLockBitstream(e->enc, &lk);
  if (st != NV_ENC_SUCCESS) {
    LOGE("nvEncLockBitstream: %s", nv_err(e, st));
    e->fn.nvEncUnmapInputResource(e->enc, map.mappedResource);
    return -1;
  }
  int64_t t1 = clock_us();

  if (lk.bitstreamSizeInBytes > e->out_cap) {
    e->out_cap = lk.bitstreamSizeInBytes * 2;
    e->out = realloc(e->out, e->out_cap);
  }
  memcpy(e->out, lk.bitstreamBufferPtr, lk.bitstreamSizeInBytes);
  pkt->data = e->out;
  pkt->size = lk.bitstreamSizeInBytes;
  pkt->keyframe = lk.pictureType == NV_ENC_PIC_TYPE_IDR || lk.pictureType == NV_ENC_PIC_TYPE_I;
  pkt->encode_ms = (t1 - t0) / 1000.0;

  e->fn.nvEncUnlockBitstream(e->enc, e->bs[i]);
  e->fn.nvEncUnmapInputResource(e->enc, map.mappedResource);
  return 0;
}

int encoder_set_rate(encoder *e, int kbps, int fps) {
  if (kbps <= 0) kbps = e->p.bitrate_kbps;
  if (fps > 0) {
    e->p.fps = fps;
    e->init.frameRateNum = (uint32_t) fps;
  }
  apply_rate(e, kbps);
  NV_ENC_RECONFIGURE_PARAMS rp = {0};
  rp.version = NV_ENC_RECONFIGURE_PARAMS_VER;
  rp.reInitEncodeParams = e->init;
  rp.reInitEncodeParams.encodeConfig = &e->cfg;
  NVENCSTATUS st = e->fn.nvEncReconfigureEncoder(e->enc, &rp);
  if (st != NV_ENC_SUCCESS) {
    LOGW("nvEncReconfigureEncoder (%d kbps, %d fps): %s", kbps, e->p.fps, nv_err(e, st));
    return -1;
  }
  e->p.bitrate_kbps = kbps;
  LOGI("NVENC: %d kbps, %d fps", kbps, e->p.fps);
  return 0;
}
