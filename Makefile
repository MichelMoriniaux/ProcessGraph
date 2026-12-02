# ----------------------------------------------------------------------------
# ProcessGraph PixInsight module - Makefile for Linux and macOS
#
# Requires the PCL SDK environment variables:
#   PCLINCDIR   -> $PCLDIR/include
#   PCLSRCDIR   -> $PCLDIR/src
#   PCLLIBDIR64 -> $PCLDIR/lib/<platform>/x64
#   PCLBINDIR64 -> PixInsight installation 'bin' directory
#
# Flags mirror what PixInsight's MakefileGenerator script produces. If they
# drift from your PCL version, regenerate with the MakefileGenerator and use
# those makefiles instead (that output is authoritative).
# ----------------------------------------------------------------------------

MODULE   := ProcessGraph
SOURCES  := $(wildcard *.cpp)
UNAME_S  := $(shell uname -s)
UNAME_M  := $(shell uname -m)
CXX      ?= g++

ifeq ($(UNAME_S),Darwin)
   PLATFORM_DEF := -D__PCL_MACOSX
   EXT          := dylib
   SHARED_FLAGS := -dynamiclib -headerpad_max_install_names
   CXX          := clang++
else
   PLATFORM_DEF := -D__PCL_LINUX
   EXT          := so
   SHARED_FLAGS := -shared -Wl,-z,noexecstack -Wl,--gc-sections
endif

CONFIG ?= release
BUILD  := build/$(CONFIG)
TARGET := $(BUILD)/$(MODULE)-pxm.$(EXT)
OBJS   := $(SOURCES:%.cpp=$(BUILD)/%.o)

CXXFLAGS_COMMON := -c -pipe -pthread -fPIC -std=c++17 -D_REENTRANT $(PLATFORM_DEF) \
                   -I"$(PCLINCDIR)" -I"$(PCLSRCDIR)/3rdparty" \
                   -fvisibility=hidden -fvisibility-inlines-hidden -fnon-call-exceptions \
                   -Wall -Wno-parentheses -Wno-unused-parameter

ifeq ($(CONFIG),debug)
   CXXFLAGS := $(CXXFLAGS_COMMON) -O0 -g
   STRIP    :=
else
   CXXFLAGS := $(CXXFLAGS_COMMON) -O3 -ffunction-sections -fdata-sections
   ifeq ($(UNAME_M),x86_64)
      CXXFLAGS += -msse4.2 -mfpmath=sse
   endif
   STRIP    := -s
endif

LIBS := -L"$(PCLLIBDIR64)" -L"$(PCLBINDIR64)/appdir" \
        -lPCL-pxi -llz4-pxi -lzstd-pxi -lzlib-pxi -lRFC6234-pxi -llcms-pxi -lcminpack-pxi -lpthread

.PHONY: all release debug clean install check-env compile_commands

all: check-env $(TARGET)

release:
	$(MAKE) CONFIG=release

debug:
	$(MAKE) CONFIG=debug

check-env:
	@test -n "$(PCLINCDIR)"   || (echo "PCLINCDIR is not set (see CLAUDE.md / PCL README)"; exit 1)
	@test -n "$(PCLLIBDIR64)" || (echo "PCLLIBDIR64 is not set"; exit 1)

$(BUILD)/%.o: %.cpp $(wildcard *.h)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $<

$(TARGET): $(OBJS)
	$(CXX) -fPIC -pthread $(SHARED_FLAGS) $(STRIP) -o $@ $(OBJS) $(LIBS)
	@echo "Built $@"

install: all
	@test -n "$(PCLBINDIR64)" || (echo "PCLBINDIR64 is not set"; exit 1)
	cp $(TARGET) "$(PCLBINDIR64)/"
	@echo "Copy rsc/icons/ProcessGraph.svg to PixInsight's module icons directory if not done yet."

# Generates compile_commands.json for clangd / VS Code IntelliSense (needs 'bear' or 'compiledb').
compile_commands:
	@command -v bear >/dev/null && bear -- $(MAKE) clean all || compiledb $(MAKE) clean all

clean:
	rm -rf build
