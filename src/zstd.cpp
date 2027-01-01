#include <algorithm>
#include <bit>
#include <history/zstd.hpp>
#include <zstd.h>
namespace history {
namespace {
struct Frames final : Codec {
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
