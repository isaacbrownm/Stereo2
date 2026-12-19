CC ?= gcc
CFLAGS ?= -O2 -march=native -fopenmp -Wall -Wno-unused-function
LIBS = -lz -lm
SRC = src/noise.c src/mesh.c src/materials.c src/sky.c src/render.c src/post.c src/png.c src/stereo.c \
      src/assets_nature.c src/assets_built.c src/import.c src/scene.c

stereomaker: $(SRC) src/main.c src/*.h
	$(CC) $(CFLAGS) $(SRC) src/main.c -o $@ $(LIBS)

clean:
	rm -f stereomaker
.PHONY: clean
