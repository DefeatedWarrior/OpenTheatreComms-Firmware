# libopus (vendored copy)

| | |
|---|---|
| What | The Opus audio codec reference implementation |
| Version | 1.6.1 |
| From | https://github.com/xiph/opus, tag `v1.6.1`, commit `22244de5a79bd1d6d623c32e72bf1954b56235be` |
| Licence | BSD 3-clause (see `COPYING`) |
| Copied | `celt/`, `silk/`, `src/`, `include/`, the three `*_sources.mk` lists, `COPYING`, `AUTHORS` |
| Left out | Per-CPU assembly ports (`arm`, `x86`, `mips`), the floating-point SILK code (`silk/float`), tests, demo programs, and the neural-network extras (`dnn/`) |
| Changed | Nothing. `CMakeLists.txt` and this file are ours |

Built in fixed point with `FIXED_POINT`, `DISABLE_FLOAT_API` and `VAR_ARRAYS`, so the same arithmetic runs on the
ESP32-S3, the ESP32-P4 and in the Mac unit tests. The Go server links the system's libopus instead (same format on the
wire; any Opus decoder plays any Opus encoder's output).

To update: copy the same folders from a newer tag, update the table and the version in `CMakeLists.txt`, run
`tools/host_test.sh`, and re-measure CPU load on a beltpack.
