# Third-party components

The following open-source components are vendored under `third_party/` so the
application and its tests build offline with MSVC. Only the files needed by
this project are included; their original license texts are kept next to them.

| Component | Version | License | Source | Files used |
|-----------|---------|---------|--------|------------|
| libsecp256k1 | v0.8.0 | MIT (`secp256k1/COPYING`) | https://github.com/bitcoin-core/secp256k1 | `include/`, selected `src/` files (`secp256k1.c`, precomputed tables, extrakeys and schnorrsig modules) |
| libxls | 1.6.4 | BSD-2-Clause (`libxls/LICENSE`) | https://github.com/libxls/libxls | `include/`, `src/{xls,ole,xlstool,endian,locale}.c`, hand-written `config.h` for MSVC |
| miniz | 3.1.2 | MIT (`miniz/LICENSE`) | https://github.com/richgel999/miniz | `miniz.c`, `miniz.h` (ZIP extraction for XLSX) |
| nlohmann/json | 3.11.3 | MIT (`nlohmann/LICENSE.MIT`) | https://github.com/nlohmann/json | `single_include/nlohmann/json.hpp` |

Notes:
- The files in `third_party/` are unmodified except for `libxls/config.h`, which
  is a minimal build configuration added for MSVC (no iconv/xlocale).
- All Bitcoin cryptography (taproot key tweaking and BIP340 Schnorr signatures)
  is performed by libsecp256k1; SHA-256, bech32/bech32m, Base58Check and
  transaction serialization are implemented in `src/crypto.cpp` and
  `src/bitcoin.cpp`.
