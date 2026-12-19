CC ?= gcc
CFLAGS ?= -O2 -march=native -fopenmp -Wall -Wno-unused-function
LIBS = -lz -lm
SRC = src/noise.c src/mesh.c src/materials.c src/sky.c src/render.c src/post.c src/png.c src/stereo.c \
      src/assets_nature.c src/assets_built.c src/import.c src/scene.c src/director.c src/world.c src/eye.c

all: stereomaker stereocheck

stereomaker: $(SRC) src/main.c src/*.h
	$(CC) $(CFLAGS) $(SRC) src/main.c -o $@ $(LIBS)

# the machine eye: fuses any autostereogram blind and measures how well it reads (docs/check.md)
stereocheck: src/eye.c src/check_main.c src/png.c src/eye.h src/sm.h
	$(CC) $(CFLAGS) -O3 src/eye.c src/check_main.c src/png.c -o $@ $(LIBS)

clean:
	rm -f stereomaker stereocheck
.PHONY: all clean
