Other people's code, unchanged:

- `libfdt/`: from [dtc](https://github.com/dgibson/dtc) 1.7.2. GPL-2.0-or-later or BSD-2-Clause.
- `dtoverlay/`: from `dtmerge` in [raspberrypi/utils](https://github.com/raspberrypi/utils), commit
  c766eb31efe7. BSD-3-Clause, Raspberry Pi Ltd.

`include/` is ours: the little of the C library that they need, for `src/vpu/libc.c`.
