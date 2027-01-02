#include "reader.hpp"
#include <algorithm>
#include <bit>
#include <history/zstd.hpp>
#include <zstd.h>
namespace history {
namespace {
#ifndef __EMSCRIPTEN__
struct Decoder final : detail::Source {
  detail::ReaderPtr source;
  Bytes base;
  std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> ctx{ZSTD_createDCtx(),
                                                           ZSTD_freeDCtx};
  std::array<char, detail::chunk> encoded;
  ZSTD_inBuffer input{encoded.data(), 0, 0};
  bool done = false;
  size_t allocated = 0;
  Decoder(detail::ReaderPtr src, Bytes prefix, Id size)
      : source(std::move(src)), base(std::move(prefix)) {
    if (!ctx ||
        ZSTD_isError(
            ZSTD_DCtx_setParameter(ctx.get(), ZSTD_d_windowLogMax, 29)) ||
        ZSTD_isError(ZSTD_DCtx_refPrefix(ctx.get(), base.data(), base.size())))
      throw Error::codec;
    refill();
    if (ZSTD_getFrameContentSize(input.src, input.size) != size)
      throw Error::corrupt;
  }
  void refill() {
    input.size = source->read(encoded.data(), encoded.size());
    input.pos = 0;
  }
  size_t read(char *out, size_t n) override {
    ZSTD_outBuffer output{out, n, 0};
    while (!done && output.pos < n) {
      if (input.pos == input.size)
        refill();
      auto before = input.pos, produced = output.pos;
      auto rc = ZSTD_decompressStream(ctx.get(), &output, &input);
      if (ZSTD_isError(rc))
        throw Error::corrupt;
#ifdef HISTORY_METRICS
      if (auto bytes = ZSTD_sizeof_DCtx(ctx.get()); bytes > allocated) {
        metrics::add(&metrics::Counts::window_bytes, bytes - allocated);
        allocated = bytes;
      }
#endif
      if (!rc) {
        char tail;
        if (input.pos != input.size || source->read(&tail, 1))
          throw Error::corrupt;
        done = true;
      } else if (input.pos == before && output.pos == produced)
        throw Error::corrupt;
    }
    metrics::add(&metrics::Counts::decoded_bytes, output.pos);
    return output.pos;
  }
};
#endif
struct Frames final : Codec
#ifndef __EMSCRIPTEN__
    ,
                      detail::StreamingCodec
#endif
{
#ifndef __EMSCRIPTEN__
  detail::ReaderPtr decoder(detail::ReaderPtr src, Bytes base,
                            Id size) const override {
    return std::make_unique<Decoder>(std::move(src), std::move(base), size);
  }
#endif
  bool refs, ldm;
  Frames(bool r, bool l) : refs(r), ldm(l) {}
  unsigned code() const override { return 1; }
  bool references() const override { return refs; }
  Result<Bytes> encode(std::string_view raw,
                       std::string_view base) const override {
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> c(ZSTD_createCCtx(),
                                                           ZSTD_freeCCtx);
    auto set = [&](ZSTD_cParameter p, int v) {
      return !ZSTD_isError(ZSTD_CCtx_setParameter(c.get(), p, v));
    };
    if (!c || !set(ZSTD_c_checksumFlag, 1) ||
        !set(ZSTD_c_enableLongDistanceMatching, ldm) ||
        (!base.empty() &&
         (!set(ZSTD_c_windowLog,
               std::max(10,
                        int(std::bit_width(base.size() + raw.size() - 1)))) ||
          ZSTD_isError(
              ZSTD_CCtx_refPrefix(c.get(), base.data(), base.size())))))
      return std::unexpected(Error::codec);
    Bytes frame(ZSTD_compressBound(raw.size()), 0);
    auto n = ZSTD_compress2(c.get(), frame.data(), frame.size(), raw.data(),
                            raw.size());
    if (ZSTD_isError(n))
      return std::unexpected(Error::codec);
    frame.resize(n);
    frame.shrink_to_fit();
    return frame;
  }
  Result<Bytes> decode(std::string_view frame, std::string_view base,
                       Id size) const override {
    if (size > (512ull << 20) ||
        ZSTD_getFrameContentSize(frame.data(), frame.size()) != size)
      return std::unexpected(Error::corrupt);
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> d(ZSTD_createDCtx(),
                                                           ZSTD_freeDCtx);
    if (!d ||
        ZSTD_isError(ZSTD_DCtx_refPrefix(d.get(), base.data(), base.size())))
      return std::unexpected(Error::codec);
    Bytes raw(size_t(size), 0);
    auto n = ZSTD_decompressDCtx(d.get(), raw.data(), raw.size(), frame.data(),
                                 frame.size());
    if (ZSTD_isError(n) || n != size)
      return std::unexpected(Error::corrupt);
    return raw;
  }
};
} // namespace
Compression zstd(bool refs, bool ldm) {
  return std::make_shared<Frames>(refs, ldm);
}
} // namespace history
