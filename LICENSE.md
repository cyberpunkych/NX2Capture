# License note

Original documents and CAP-02 telemetry sources in this repository are
Copyright (c) 2026 switch2-dev contributors.
They are provided for project use. A source license for future SDK code will
be chosen before libraries are written. Until then, treat the documents as
all-rights-reserved project notes.

## Upstream material

This milestone audits public projects. Their code is **not** copied here.
Any later reuse must keep the upstream license, copyright, and notices.

| Project | License recorded from upstream | Notes |
| --- | --- | --- |
| [calbeeb/OunceDVR](https://github.com/calbeeb/OunceDVR) | Mixed | `stream-module/`, `stream-conf/`, `client/` MIT. `ounce-subsdk/` GPL-2.0. `nx-subsdk/` GPL-2.0 (kaiHEN attach files). `kaihen-patched/` GPL-2.0 with ISC `libkaihen`. `hbloader-patched/` ISC, with OunceDVR additions MIT. |
| [exelix11/SysDVR](https://github.com/exelix11/SysDVR) | GPL-2.0 | Switch 1 sysmodule. Do not vendor into a differently licensed SDK. |
| [masagrator/Status-Monitor-Overlay](https://github.com/masagrator/Status-Monitor-Overlay) | GPL-2.0 | Switch 1 Tesla overlay. Project archived. |
| [Olmectron/nx2-flow](https://github.com/Olmectron/nx2-flow) | Mixed; GitHub SPDX unset | Root has no `LICENSE`. `menu/` GPL-2.0-or-later. `loader/` MIT. `standin.nso` GPL-2.0-only. Third-party trees keep their own licenses. |
| [ouncebrew/ounce-devkit](https://github.com/ouncebrew/ounce-devkit) | MIT | Installed libraries have their own licenses. |
| [ouncebrew/libounce](https://github.com/ouncebrew/libounce) | ISC | libnx portions ISC. mimalloc MIT. Installed as `libounce 20261127-1`. |
| [ouncebrew/ouncevk](https://github.com/ouncebrew/ouncevk) | Mesa / MIT notices | GitHub SPDX unset. Installed `ouncevk 20261123.1-1` ships Mesa and zlib notices. |
| kaiHEN `libkaihen` | ISC | Installed as `libkaihen 20261201.1-1`. kaiHEN itself is described by OunceDVR as GPL-2.0. |
| devkitPro `switch-sdl2` | zlib | Installed `2.28.5-4`. |

GPL-2.0 and GPL-2.0-or-later code cannot be copied into a later MIT/ISC SDK
without making that SDK GPL. Prefer public libounce / OunceVK / SDL2 APIs
and original implementation.
