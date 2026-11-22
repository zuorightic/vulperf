# VUL native CoreMark speed test.
#
#   make build   generate and build the VUL simulator into obj_dir
#   make run     build, then run it with COREMARK_BIN from the environment
#   make clean   remove the generated simulator
#
# vulsimgen writes release.sh (-O3), build.sh (-g -O2) and debug.sh
# (sanitizers); CONFIG selects one, release by default.
#
# `make -C vulsrc/coremark` runs inside this directory, so use an absolute
# COREMARK_BIN; `bash vulsrc/coremark/run.sh` resolves caller-relative paths.
VULSIMGEN ?= ../../vultools/vulsimgen
MODEL ?= ../CoreMarkMain.cpp
LIBDIR ?= ../../vultools/vullib
CONFIG ?= release

ifeq ($(CONFIG),release)
SCRIPT := release.sh
BIN := CoreMarkMain_O3
else ifeq ($(CONFIG),debug)
SCRIPT := debug.sh
BIN := CoreMarkMain_debug
else
SCRIPT := build.sh
BIN := CoreMarkMain
endif

# One build directory per configuration; vulsimgen -f regenerates its output
# directory, so sharing one would discard the other builds.
OUTDIR ?= obj_dir/$(CONFIG)

.PHONY: all build run clean
all: build

build:
	$(VULSIMGEN) -m $(MODEL) -l $(LIBDIR) -o $(OUTDIR) -f
	cd $(OUTDIR) && bash $(SCRIPT)

run: build
	./$(OUTDIR)/$(BIN)

clean:
	rm -rf $(OUTDIR)
