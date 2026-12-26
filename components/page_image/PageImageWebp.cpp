// ComInkOS: WebP pages for PageImage (see PageImage.h), in a file of its own
// for the libwebp internals it uses.

#include "PageImageWebp.h"

#include "page_image_port.h"
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>
#include <new>

// libwebp: the public decoder API, and the frame decoder and worker hooks
// underneath it (pinned release, third_party/libwebp). Its worker states are
// named OK / WORK / NOT_OK, and the ESP32 ROM header ets_sys.h (through the
// FreeRTOS headers above) already has an OK: libwebp's are
// renamed for this file.
#define OK WEBP_WORKER_OK
#define WORK WEBP_WORKER_WORK
#define NOT_OK WEBP_WORKER_NOT_OK
#include "src/dec/vp8i_dec.h"
#include "src/dec/webpi_dec.h"
#include "src/dsp/dsp.h"
#include "src/utils/rescaler_utils.h"
#include "src/utils/thread_utils.h"
#include "src/webp/decode.h"

namespace page_image {

namespace {

// As in PageImage.cpp.
constexpr int kMaxImageSide = 16384;

uint8_t* allocPsram(const size_t bytes) {
  return static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

void* allocWork(const size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

inline bool cancelled(const volatile bool* cancel) { return cancel && *cancel; }

void yieldSometimes(uint32_t& lastYieldMs) {
  const uint32_t now = millis();
  if (now - lastYieldMs >= 200) {
    delay(1);
    lastYieldMs = millis();
  }
}

inline uint8_t onWhite(const uint8_t gray, const uint8_t alpha) {
  return static_cast<uint8_t>((gray * alpha + 255u * (255u - alpha)) / 255u);
}

// ---- WebP ------------------------------------------------------------------

// libwebp's worker thread, as a FreeRTOS task instead of a pthread. The lossy
// decoder parses the coefficients of each macroblock row and hands the band to
// the worker (rebuilding the pixels, then the rescaler; libwebp skips the
// in-loop filter when shrinking) while it goes on to the next band, so the two
// halves run on both cores. It runs at the main loop's priority with no core
// affinity: at idle priority (like RowHelper) it got almost no time on core 1,
// where the main loop keeps running, and the decode was slower than on one core.
// When the task cannot be made (internal RAM short), Reset() still succeeds and
// each band runs in the decoding task instead: libwebp would otherwise stop the
// whole decode with "thread initialization failed" (review W2).
struct WebpWorkerTask {
  TaskHandle_t task = nullptr;
  SemaphoreHandle_t go = nullptr;
  SemaphoreHandle_t done = nullptr;
  volatile bool quit = false;
  // A launched job whose `done` has not been taken yet. Only the decoding
  // task reads and writes it: worker->status is set by the worker task and
  // may already read OK before its `done` is given.
  bool pending = false;
  WebPWorker* worker = nullptr;
  // Speed stage P0: time the worker spent on bands, and time the decoding
  // task spent in Sync() waiting for one to finish (microseconds).
  int64_t workUs = 0;
  int64_t waitUs = 0;
};

constexpr uint32_t kWebpWorkerStackBytes = 8 * 1024;

// Speed stage P4 (libwebp patch: VP8Decoder::alloc_mb_data): one row of
// reconstruction data (about 62 KB for a 1280 px page: 784
// bytes per macroblock, rewritten for each one) in internal RAM when that
// leaves enough for the rest of the firmware, else in PSRAM as before.
constexpr size_t kInternalReserveBytes = 64 * 1024;

void* allocMbData(const size_t size) {
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= size &&
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= size + kInternalReserveBytes) {
    if (void* p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) return p;
  }
  return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void freeMbData(void* p) { heap_caps_free(p); }

int internalRows(const VP8Decoder* dec) {
  int rows = 0;
  for (const void* p : dec->mb_data_mem) {
    if (p && esp_ptr_internal(p)) rows++;
  }
  return rows;
}
constexpr UBaseType_t kWebpWorkerPriority = 1;

void webpWorkerLoop(void* arg) {
  auto* impl = static_cast<WebpWorkerTask*>(arg);
  for (;;) {
    xSemaphoreTake(impl->go, portMAX_DELAY);
    if (impl->quit) break;
    WebPWorker* const worker = impl->worker;
    const int64_t start = esp_timer_get_time();
    if (worker->hook && !worker->hook(worker->data1, worker->data2)) worker->had_error = 1;
    impl->workUs += esp_timer_get_time() - start;  // read by the decoding task after `done`
    worker->status = OK;
    xSemaphoreGive(impl->done);
  }
  xSemaphoreGive(impl->done);
  vTaskDelete(nullptr);
}

void webpWorkerInit(WebPWorker* const worker) {
  memset(worker, 0, sizeof(*worker));
  worker->status = NOT_OK;
}

void webpWorkerDestroy(WebpWorkerTask* impl) {
  if (impl->go) vSemaphoreDelete(impl->go);
  if (impl->done) vSemaphoreDelete(impl->done);
  delete impl;
}

int webpWorkerSync(WebPWorker* const worker) {
  auto* impl = static_cast<WebpWorkerTask*>(worker->impl);
  if (impl && impl->pending) {
    const int64_t start = esp_timer_get_time();
    xSemaphoreTake(impl->done, portMAX_DELAY);
    impl->waitUs += esp_timer_get_time() - start;
    impl->pending = false;
  }
  return !worker->had_error;
}

void webpWorkerExecute(WebPWorker* const worker) {
  if (worker->hook && !worker->hook(worker->data1, worker->data2)) worker->had_error = 1;
}

int webpWorkerReset(WebPWorker* const worker) {
  worker->had_error = 0;
  if (worker->status < OK) {
    auto* impl = new (std::nothrow) WebpWorkerTask;
    if (impl) {
      impl->worker = worker;
      impl->go = xSemaphoreCreateBinary();
      impl->done = xSemaphoreCreateBinary();
      if (!impl->go || !impl->done ||
          xTaskCreatePinnedToCore(&webpWorkerLoop, "WebpRows", kWebpWorkerStackBytes, impl, kWebpWorkerPriority,
                                  &impl->task, tskNO_AFFINITY) != pdPASS) {
        webpWorkerDestroy(impl);
        impl = nullptr;
      }
    }
    if (!impl) LOG_ERR("PGI", "WebP worker task not made: one core");
    worker->impl = impl;  // nullptr: Launch() runs each band here
    worker->status = OK;
    return 1;
  }
  return webpWorkerSync(worker);
}

void webpWorkerLaunch(WebPWorker* const worker) {
  auto* impl = static_cast<WebpWorkerTask*>(worker->impl);
  if (!impl) {
    webpWorkerExecute(worker);
    return;
  }
  worker->status = WORK;
  impl->pending = true;
  xSemaphoreGive(impl->go);
}

void webpWorkerEnd(WebPWorker* const worker) {
  auto* impl = static_cast<WebpWorkerTask*>(worker->impl);
  if (impl) {
    webpWorkerSync(worker);
    impl->quit = true;
    xSemaphoreGive(impl->go);
    xSemaphoreTake(impl->done, portMAX_DELAY);  // the task's last act
    webpWorkerDestroy(impl);
    worker->impl = nullptr;
  }
  worker->status = NOT_OK;
}

bool installWebpWorker() {
  static const bool installed = [] {
    static const WebPWorkerInterface iface = {webpWorkerInit,   webpWorkerReset,   webpWorkerSync,
                                              webpWorkerLaunch, webpWorkerExecute, webpWorkerEnd};
    return WebPSetWorkerInterface(&iface) != 0;
  }();
  return installed;
}

// VP8's Y (16..235) to full-range gray, as JPEG gives.
void buildStudioToFull(uint8_t lut[256]) {
  for (int v = 0; v < 256; v++) lut[v] = static_cast<uint8_t>(std::clamp((v - 16) * 255 / 219, 0, 255));
}

// libwebp's own output stage (WebPInitCustomIo: the rescaler) driven from the
// frame decoder, with a cancel check and the odd yield put in front of its put
// callback, and its YUV rescaling cut down to Y (below). `params` comes first:
// libwebp's callbacks take io->opaque as their WebPDecParams, and so the
// wrappers get back to the rest from the same pointer.
struct RescaledRows {
  WebPDecParams params;
  int (*setup)(VP8Io*);
  int (*put)(const VP8Io*);
  const volatile bool* cancel;
  uint32_t lastYieldMs;
};

// As libwebp's Rescale() (io_dec.c): feed new source rows, emit output rows.
int rescaleRows(const uint8_t* src, const int stride, int newLines, WebPRescaler* const scaler) {
  int linesOut = 0;
  while (newLines > 0) {
    const int linesIn = WebPRescalerImport(scaler, newLines, src, stride);
    src += static_cast<ptrdiff_t>(linesIn) * stride;
    newLines -= linesIn;
    linesOut += WebPRescalerExport(scaler);
  }
  return linesOut;
}

// libwebp's EmitRescaledYUV() without U and V (speed stage P2): the gray page
// uses Y only, and shrinking U and V was about a third of the rescaler's work.
// Y is premultiplied by alpha as libwebp does it, so that its alpha output
// stage (emit_alpha, unchanged) can unmultiply it again.
int emitRescaledY(const VP8Io* const io, WebPDecParams* const p) {
  if (WebPIsAlphaMode(p->output->colorspace) && io->a != nullptr) {
    // The rows are not used for prediction any more (libwebp keeps its own
    // copy of the top samples), so they may be changed in place.
    WebPMultRows(const_cast<uint8_t*>(io->y), io->y_stride, io->a, io->width, io->mb_w, io->mb_h, 0);
  }
  return rescaleRows(io->y, io->y_stride, io->mb_h, p->scaler_y);
}

int rescaledRowsSetup(VP8Io* const io) {
  auto* ctx = static_cast<RescaledRows*>(io->opaque);
  if (!ctx->setup(io)) return 0;
  // Only when shrinking: at 1/1 libwebp copies the planes instead.
  if (io->use_scaling && !WebPIsRGBMode(ctx->params.output->colorspace)) ctx->params.emit = emitRescaledY;
  return 1;
}

int rescaledRowsPut(const VP8Io* const io) {
  auto* ctx = static_cast<RescaledRows*>(io->opaque);
  if (cancelled(ctx->cancel)) return 0;  // stops the decoder (user abort)
  yieldSometimes(ctx->lastYieldMs);
  return ctx->put(io);
}

// As WebPDecode() does it for lossy WebP, except that the frame decoder uses
// both cores (our worker task: VP8GetThreadMethod() never asks for it, as
// WEBP_USE_THREAD is not defined here). The parsed bands of macroblock rows go
// to the worker, which rebuilds their pixels and shrinks them, while the next
// band is parsed. On one core when the worker cannot be had or the image is
// too narrow to be worth it. The whole file is in memory, so no incremental
// decoder is needed; a cancel stops it at the next band of rows.
bool decodeWebpFrameRescaled(const uint8_t* data, const size_t size, const WebPHeaderStructure& headers,
                             WebPDecoderConfig& config, DecodeInfo& info, const volatile bool* cancel) {
  auto* ctx = static_cast<RescaledRows*>(allocWork(sizeof(RescaledRows)));
  VP8Decoder* dec = nullptr;
  bool ok = false;
  if (!ctx || !(dec = VP8New())) {
    LOG_ERR("PGI", "OOM: WebP decoder");
    info.error = "webp-oom";
  } else {
    memset(ctx, 0, sizeof(*ctx));
    WebPResetDecParams(&ctx->params);
    ctx->params.output = &config.output;
    ctx->params.options = &config.options;
    ctx->cancel = cancel;
    ctx->lastYieldMs = millis();
    VP8Io io;
    VP8InitIo(&io);
    io.data = data + headers.offset;
    io.data_size = size - headers.offset;
    WebPInitCustomIo(&ctx->params, &io);  // io.opaque = &ctx->params == ctx
    ctx->setup = io.setup;
    io.setup = rescaledRowsSetup;
    ctx->put = io.put;
    io.put = rescaledRowsPut;
    dec->alpha_data = headers.alpha_data;
    dec->alpha_data_size = headers.alpha_data_size;
    if (!VP8GetHeaders(dec, &io)) {
      LOG_ERR("PGI", "WebP frame header not readable (status %d)", dec->status);
      info.error = "webp-header";
      info.errorCode = dec->status;
    } else {
      const VP8StatusCode status = WebPAllocateDecBuffer(io.width, io.height, &config.options, &config.output);
      if (status != VP8_STATUS_OK) {
        LOG_ERR("PGI", "WebP output buffer rejected (status %d)", status);
        info.error = "webp-buffer";
        info.errorCode = status;
      } else {
        // 2: the worker rebuilds the pixels of each macroblock row as well as
        // filtering and output. 1 (the worker only outputs) measured the same
        // (speed stage P1): either way one core has about 1.25 s of a page.
        dec->mt_method = installWebpWorker() && io.width >= MIN_WIDTH_FOR_THREADS ? 2 : 0;
        // Speed stages P3 / P4 (libwebp patch, scripts/libwebp_patches): the
        // gray page needs Y only, so U and V are not reconstructed; the
        // per-row reconstruction data goes to internal RAM when there is room.
        // Together about 17% faster (1,151 -> 957 ms for a 1280x1780 page).
        dec->skip_uv = 1;
        dec->alloc_mb_data = allocMbData;
        dec->free_mb_data = freeMbData;
        ok = VP8Decode(dec, &io) != 0;
        info.webpInternalRows = static_cast<uint8_t>(internalRows(dec));
        // The worker task lives until VP8Delete(): how much of its stack the
        // deepest band left unused (review W3), and whether there was one.
        if (const auto* impl = static_cast<const WebpWorkerTask*>(dec->worker.impl)) {
          info.webpTwoCores = true;
          info.webpStackFree = uxTaskGetStackHighWaterMark(impl->task);
          info.webpWorkUs = impl->workUs;
          info.webpWaitUs = impl->waitUs;
        }
        if (!ok && cancelled(cancel)) {
          info.error = "cancelled";
        } else if (!ok) {
          LOG_ERR("PGI", "WebP decode failed (status %d: %s)", dec->status, dec->error_msg ? dec->error_msg : "");
          info.error = "webp-decode";
          info.errorCode = dec->status;
        }
      }
    }
  }
  if (dec) VP8Delete(dec);  // also ends the worker task
  free(ctx);
  return ok;
}

// The output both decoders write: YUV (YUVA with alpha) at the 1/n size, Y
// straight into `out`; U, V and A in `planes` (planeBytes()). Y comes out in
// VP8's 16..235 range, also from lossless WebP (libwebp converts its RGB with
// the same formula). U and V are not used (lossy WebP does not even write
// them when shrinking), but libwebp checks that the buffers are there.
size_t planeBytes(const GrayImage& out, const bool alpha) {
  const size_t chroma = static_cast<size_t>((out.width() + 1) / 2) * ((out.height() + 1) / 2);
  return chroma * 2 + (alpha ? static_cast<size_t>(out.width()) * out.height() : 0);
}

void setYuvOutput(WebPDecoderConfig& config, GrayImage& out, uint8_t* planes, const bool alpha, const bool scaled) {
  const int outWidth = out.width();
  const int outHeight = out.height();
  const size_t chromaBytes = static_cast<size_t>((outWidth + 1) / 2) * ((outHeight + 1) / 2);
  config.options.use_scaling = scaled;
  config.options.scaled_width = outWidth;
  config.options.scaled_height = outHeight;
  WebPDecBuffer& output = config.output;
  output.colorspace = alpha ? MODE_YUVA : MODE_YUV;
  output.is_external_memory = 1;
  WebPYUVABuffer& yuv = output.u.YUVA;
  yuv.y = out.pixels();
  yuv.y_stride = outWidth;
  yuv.y_size = static_cast<size_t>(outWidth) * outHeight;
  yuv.u = planes;
  yuv.u_stride = (outWidth + 1) / 2;
  yuv.u_size = chromaBytes;
  yuv.v = planes + chromaBytes;
  yuv.v_stride = (outWidth + 1) / 2;
  yuv.v_size = chromaBytes;
  if (alpha) {
    yuv.a = planes + chromaBytes * 2;
    yuv.a_stride = outWidth;
    yuv.a_size = static_cast<size_t>(outWidth) * outHeight;
  }
}

// Y to full-range gray, on white where there is alpha.
void finishGray(GrayImage& out, const uint8_t* alphaPlane) {
  uint8_t lut[256];
  buildStudioToFull(lut);
  uint8_t* p = out.pixels();
  const size_t count = static_cast<size_t>(out.width()) * out.height();
  if (alphaPlane) {
    for (size_t i = 0; i < count; i++) p[i] = onWhite(lut[p[i]], alphaPlane[i]);
  } else {
    for (size_t i = 0; i < count; i++) p[i] = lut[p[i]];
  }
}

// Lossy WebP (VP8, with or without an alpha chunk): libwebp's own rescaler,
// out to YUV(A) at the 1/n size (setYuvOutput()), Y only: U and V are neither
// rebuilt (skip_uv) nor shrunk (emitRescaledY()). libwebp's rescaler beat an
// area average of our own on the full-size rows (stage W2 measured both).
// An alpha chunk is a lossless image of its own, decoded at full size: one
// byte per source pixel for the plane, and, unless it only uses a palette, 4
// more while decoding (2 MB + 8 MB for a 1200x1700 page). When that is not
// free the page fails as "webp-alpha-memory".
bool decodeWebpLossy(const uint8_t* data, const size_t size, const WebPHeaderStructure& headers, const bool alpha,
                     GrayImage& out, DecodeInfo& info, const volatile bool* cancel) {
  auto* config = static_cast<WebPDecoderConfig*>(allocWork(sizeof(WebPDecoderConfig)));
  uint8_t* planes = static_cast<uint8_t*>(allocPsram(planeBytes(out, alpha)));
  bool ok = false;
  if (!config || !planes || !WebPInitDecoderConfig(config)) {
    LOG_ERR("PGI", "Cannot hold %dx%d decoded WebP", out.width(), out.height());
    info.error = "webp-buffer";
  } else {
    setYuvOutput(*config, out, planes, alpha,
                 out.width() != info.sourceWidth || out.height() != info.sourceHeight);
    ok = decodeWebpFrameRescaled(data, size, headers, *config, info, cancel);
    if (!ok && alpha && info.errorCode == VP8_STATUS_OUT_OF_MEMORY) info.error = "webp-alpha-memory";
    if (ok) finishGray(out, alpha ? config->output.u.YUVA.a : nullptr);
  }
  free(config);
  free(planes);
  return ok;
}

// Lossless WebP (VP8L) keeps the whole image as 32-bit ARGB while decoding
// (it may copy from anywhere above), about 4 bytes per source pixel: 15 MB
// for a 1600x2400 page, more than the PSRAM. It is decoded only when that
// much is free in one block once the output is allocated, through libwebp's
// own rescaler into YUV(A) at the 1/n size like lossy WebP (RGBA output took
// 4 bytes per output pixel more and failed on pages that fit otherwise).
bool decodeWebpLossless(const uint8_t* data, const size_t size, const bool alpha, GrayImage& out, DecodeInfo& info,
                        const volatile bool* cancel) {
  constexpr size_t kChunkBytes = 32 * 1024;
  constexpr size_t kHeadroomBytes = 1024 * 1024;  // the rest of the decoder, other tasks
  auto* config = static_cast<WebPDecoderConfig*>(allocWork(sizeof(WebPDecoderConfig)));
  uint8_t* planes = static_cast<uint8_t*>(allocPsram(planeBytes(out, alpha)));
  WebPIDecoder* idec = nullptr;
  bool ok = false;
  const uint64_t needed = static_cast<uint64_t>(info.sourceWidth) * info.sourceHeight * 4 + kHeadroomBytes;
  const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!config || !planes || !WebPInitDecoderConfig(config)) {
    LOG_ERR("PGI", "Cannot hold %dx%d decoded WebP", out.width(), out.height());
    info.error = "webp-buffer";
  } else if (needed > largest) {
    LOG_ERR("PGI", "Lossless WebP too large: %dx%d needs %llu bytes, %u free", info.sourceWidth, info.sourceHeight,
            static_cast<unsigned long long>(needed), static_cast<unsigned>(largest));
    info.error = "webp-too-large";
  } else {
    setYuvOutput(*config, out, planes, alpha,
                 out.width() != info.sourceWidth || out.height() != info.sourceHeight);
    idec = WebPIDecode(nullptr, 0, config);
    if (!idec) {
      info.error = "webp-setup";
    } else {
      // Fed a chunk at a time, so a cancel is noticed between chunks.
      uint32_t lastYieldMs = millis();
      size_t fed = 0;
      VP8StatusCode status = VP8_STATUS_SUSPENDED;
      while (status == VP8_STATUS_SUSPENDED && fed < size && !cancelled(cancel)) {
        fed = std::min(size, fed + kChunkBytes);
        status = WebPIUpdate(idec, data, fed);  // total bytes so far; nothing is copied
        yieldSometimes(lastYieldMs);
      }
      ok = status == VP8_STATUS_OK;
      if (!ok && cancelled(cancel)) {
        info.error = "cancelled";
      } else if (!ok) {
        LOG_ERR("PGI", "Lossless WebP decode failed (status %d)", status);
        info.error = "webp-decode";
        info.errorCode = status;
      } else {
        finishGray(out, alpha ? config->output.u.YUVA.a : nullptr);
      }
    }
  }
  if (idec) WebPIDelete(idec);
  free(config);
  free(planes);
  return ok;
}

}  // namespace

// WebP: lossy (VP8) on both cores through libwebp's rescaler, lossless (VP8L)
// when it fits in memory. Animations are not shown. The 1/2^n size is chosen
// as for PNG; libwebp decodes the whole image whatever the scale.
bool decodeWebp(const uint8_t* data, const size_t size, const int boxWidth, const int boxHeight, GrayImage& out,
                DecodeInfo& info, const volatile bool* cancel, const int maxScale) {
  WebPBitstreamFeatures features;
  const VP8StatusCode featureStatus = WebPGetFeatures(data, size, &features);
  WebPHeaderStructure headers;
  memset(&headers, 0, sizeof(headers));
  headers.data = data;
  headers.data_size = size;
  headers.have_all_data = 1;
  if (featureStatus != VP8_STATUS_OK) {
    LOG_ERR("PGI", "WebP header not readable (status %d)", featureStatus);
    info.error = "webp-header";
    info.errorCode = featureStatus;
    return false;
  }
  info.sourceWidth = features.width;
  info.sourceHeight = features.height;
  info.webpLossless = features.format == 2;
  info.webpAlpha = features.has_alpha != 0;
  if (features.has_animation) {
    LOG_ERR("PGI", "Animated WebP not supported");
    info.error = "webp-animated";
    return false;
  }
  const VP8StatusCode headerStatus = WebPParseHeaders(&headers);
  if (headerStatus != VP8_STATUS_OK) {
    LOG_ERR("PGI", "WebP chunks not readable (status %d)", headerStatus);
    info.error = "webp-header";
    info.errorCode = headerStatus;
    return false;
  }
  const int width = info.sourceWidth;
  const int height = info.sourceHeight;
  int scale = 1;
  if (width > 0 && height > 0) {
    int shownWidth, shownHeight;
    fitSize(width, height, boxWidth, boxHeight, &shownWidth, &shownHeight);
    for (const int candidate : {8, 4, 2}) {
      if (candidate > maxScale) continue;
      if ((width + candidate - 1) / candidate >= shownWidth && (height + candidate - 1) / candidate >= shownHeight) {
        scale = candidate;
        break;
      }
    }
  }
  info.jpegScale = scale;  // logged as the decode scale
  const int outWidth = (width + scale - 1) / scale;
  const int outHeight = (height + scale - 1) / scale;
  if (width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide ||
      !fitsDecodeLimits(outWidth, outHeight) || !out.allocate(outWidth, outHeight)) {
    LOG_ERR("PGI", "Cannot hold %dx%d decoded WebP", outWidth, outHeight);
    info.error = "webp-buffer";
    return false;
  }
  const bool ok = info.webpLossless ? decodeWebpLossless(data, size, info.webpAlpha, out, info, cancel)
                                    : decodeWebpLossy(data, size, headers, info.webpAlpha, out, info, cancel);
  if (!ok) out.release();
  return ok;
}

}  // namespace page_image
