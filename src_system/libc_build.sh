# Third-Millennium OS - rebuilds the system's C library (antem_libc) with tcc
#
#   cd /system/src/libc
#   ./build.sh
#
# makes libantem.a in this folder, from the sources next to it. The
# programs tcc makes are linked with /system/lib/tcc/libantem.a: to use
# the new one, copy it there:
#   cp libantem.a /system/lib/tcc/libantem.a
tcc -c -DGFX_BACKBUFFER_PTR -I. -I./antem_libc antem_libc/stdio.c antem_libc/stdlib.c antem_libc/string.c antem_libc/gui_surface.c antem_libc/gui_dialog.c antem_libc/svg.c antem_libc/image.c antem_libc/jpeg.c antem_libc/ai.c gfx.c
tcc -ar rcs libantem.a stdio.o stdlib.o string.o gui_surface.o gui_dialog.o svg.o image.o jpeg.o ai.o gfx.o
echo libantem.a is ready: cp libantem.a /system/lib/tcc/libantem.a to use it
