# The iPod Video's program for its video chip

`bcmvideo.bin` runs on the BCM2722, the VideoCore II chip that drives the iPod Video's screen. It decodes H.264 and puts the pictures on the screen by a clock the iPod gives it. `make zip` ships it as `.rockbox/bcmvideo.bin`; `../h264-bcm.c` starts it when a video opens and puts Apple's program back when the video closes. Everything here is free software, GPL version 2 or later. Nothing of Apple's or Broadcom's is in it.

## Where it comes from

- [ProkBox5g](https://github.com/prokbox/prokbox5g) by prokopto-dev, commit d8685854: the program (`bcmfw/`), the compiler for the chip (`tools/bcmre/vc2cc.py` and the files it needs, here in `tools/`) and `scripts/prokbox_header.py`. Its documents on the chip, which comments here refer to as `docs/`, are in that repository.
- It came by way of [PodBox](https://github.com/anthonyfletcher/podbox) by Anthony Fletcher, commit a12e86586c, whose addition to the program, an MPEG-4 image, isn't built here.

Only the files this image is made of are here. New for RockWheel:

- `video/show.c`, `video/show.h`: decoded pictures wait for their time, up to eight of them, and the player's strip is laid over them.
- `h264/gen_cavlc.py`, `h264/cavlc_vc2.S`: the reading of coefficients, written for this chip.
- `build.py`: ProkBox5g's `bcmfw/build.py` and `mkvideo.py`, cut down to this image.

Changed for RockWheel: `bcmfw.h`, `config.h`, `dma.c`, `dma.h`, `hostproto.c`, `hostproto.h`, `lcd.c`, `main.c`, `video/disp.c`, `video/disp.h`, `video/video.c`, `video/video.h`, and in `h264/` `cavlc.c`, `deblock.c`, `gen_tables.py`, `gen_vpu.py`, `h264.c`, `h264.h`, `h264_dsp.h`, `h264_int.h`, `idct.c`, `inter.c`, `mb.c`, `mc.c`, `mvpred.c`, `slice.c`, `vlc_tables.c`, `vpu_kernels.S`, `vpu_kernels.h`. In the tools only paths differ.

## Building it

A firmware build needs none of this: `bcmvideo.bin` is kept in the repository. To make it again:

    VC4_GCC=/path/to/vc4-elf-gcc ./build.py

`./build.py --check` tells whether `bcmvideo.bin` is what the sources make, byte for byte. When the program changes, put the size and the checksum that `build.py` prints into `../h264-bcm.c`, and mind that `hostproto.h` is shared with the iPod's side.

The compiler is GCC 6.2.1 for the VideoCore IV, whose output `tools/vc2cc.py` turns into the VideoCore II's instructions: <https://github.com/puppeh/gcc-vc4>, commit 0fe4b83897341742f9df65797474cb0feab4b377. Only the compiler itself is needed, no assembler and no libraries:

    ../gcc-vc4/configure --target=vc4-elf --prefix=$PREFIX --enable-languages=c \
        --without-headers --with-newlib --disable-nls --disable-ssp \
        --disable-decimal-float --disable-threads --disable-lto \
        --disable-werror --with-system-zlib --without-isl
    make all-gcc && make install-gcc

It wants GMP, MPFR and MPC. A compiler newer than itself needs `CXX="g++ -std=gnu++98"` (or `clang++`), and in `gcc/fibonacci_heap.h`, `union_with()`, `heapb->min->compare (heapa->min)` must read `heapb->m_min->compare (heapa->m_min)`. On a Mac with an Apple chip, set `host_hook_obj=host-default.o` in `gcc/Makefile` after `make configure-gcc`.

`h264/vlc_tables.c` and the `.S` files `h264/cavlc_vc2.S`, `h264/vpu_kernels.S`, `video/disp_kernels.S`, `video/jobs_kernels.S` and `video/bschk_kernels.S` are written by the `gen_*.py` beside them; change those and run them, not the output.
