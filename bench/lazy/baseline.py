"""Instrument a disposable source export of 087daf7 for the lazy read comparison."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
header = root / "include/history/metrics.hpp"
counts = Path("include/history/metrics.hpp").read_text().split("#ifdef")[0]
header.write_text(counts + """
inline Counts counters;
inline Counts get() { return counters; }
inline void reset() { counters = {}; }
}
""")

def patch(name, anchor, code):
    file = root / "src" / (name + ".cpp")
    source = file.read_text()
    assert source.count(anchor) == 1
    file.write_text('#include <history/metrics.hpp>\n' + source.replace(anchor, anchor + '\n' + code))

patch("filesystem", 'metadata(const fs::path &p) {', '++metrics::counters.metadata_reads;')
patch("filesystem", 'before->bytes = std::move(raw);', '''
(path.extension() == ".csv" ? metrics::counters.source_bytes : metrics::counters.archive_bytes) += n;''')
patch("sqlite", 'o.value->assign(static_cast<const char *>(v.getBlob()), v.getBytes());', '''
if (key != "catalog") metrics::counters.blob_bytes += v.getBytes();''')
patch("core", 'Result<Bytes> raw = r.codec ? codec->decode(*obj->value, base, r.content.size)\n                              : Result<Bytes>(std::move(*obj->value));', '''
++metrics::counters.entries;
metrics::counters.decoded_bytes += r.content.size;
metrics::counters.base_bytes += base.size();
++metrics::counters.verifications;''')
patch("archive", 'mz_zip_reader_extract_to_mem(&zip, unsigned(i), raw.data(), size, 0));', '''
if (i + 1 < mz_zip_reader_get_num_files(&zip)) {
  ++metrics::counters.entries;
  metrics::counters.decoded_bytes += size;
  ++metrics::counters.verifications;
}''')
