# BearSSL 0.6

[BearSSL](https://bearssl.org/) 0.6 by Thomas Pornin (MIT licence, `LICENSE.txt`), unchanged:
`inc/` and `src/` from `bearssl-0.6.tar.gz` (SHA-256
`6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14`), as melee-wii carries it.

The TLS client of the launcher's Check for updates (`wii/src/net/nk_tls.c`). The build
(`wii/cmake/Wii.cmake`) turns off the parts that need an operating system (time, `/dev/urandom`) or
another CPU; the port gives it the time and its seed (`wii/src/net/nk_entropy.c`).
