# libpmsoft: projectM 2.0.1 (MilkDrop presets, LGPL 2.1) drawn on the CPU through softgl, a small software
# OpenGL 1.x subset, for the music player's MilkDrop visualizer. Built on its own because projectM is old C++
# (gnu++98, exceptions) and the app is built with gnu++17, -fno-exceptions and -fno-rtti. See CHANGES.md for
# what differs from upstream projectM.
#
# make             builds lib/libpmsoft.a with devkitPPC for wut
# make HOST=1      builds lib/libpmsoft-host.a and test_main with the system's gcc, to try it on a PC
#
# presets/ holds the MilkDrop presets built into the app, the same set the WiiJukebox build embeds (see
# presets/README.md). tools/pack-presets.py packs them into presets.bin, which is committed so the build needs
# no Python.

ifeq ($(HOST),)
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitPro")
endif
include $(DEVKITPRO)/wut/share/wut_rules
ARCH	:=	$(MACHDEP) -D__WIIU__ -D__WUT__ -I$(DEVKITPRO)/wut/include -ffunction-sections -fdata-sections
LIB		:=	lib/libpmsoft.a
OBJDIR	:=	build
else
CC		?=	gcc
CXX		?=	g++
AR		?=	ar
ARCH	:=
LIB		:=	lib/libpmsoft-host.a
OBJDIR	:=	build-host
endif

OPT		?=	-O2
# -fsigned-char: projectM's parser keeps fs.get() in a char and compares it with EOF, which is never true with
# PowerPC's unsigned char.
PMDEFS	:=	-fsigned-char -DLINUX -DGODMODEU_SOFTGL -DDISABLE_NATIVE_PRESETS -DCMAKE_INSTALL_PREFIX='""'
CFLAGS_	:=	$(OPT) $(ARCH) -std=gnu99 -Wall -Isoftgl/include
CXXFLAGS_ :=	$(OPT) $(ARCH) -std=gnu++98 -Wno-deprecated -Wno-deprecated-declarations $(PMDEFS) \
			-Isoftgl/include -Iprojectm -Iprojectm/Renderer -Iprojectm/MilkdropPresetFactory -Iinclude

PM_TOP	:=	projectM.cpp PCM.cpp Preset.cpp fftsg.cpp KeyHandler.cpp timer.cpp wipemalloc.cpp \
			PresetLoader.cpp PresetChooser.cpp PipelineMerger.cpp ConfigFile.cpp TimeKeeper.cpp \
			PresetFactory.cpp PresetFactoryManager.cpp
PM_REN	:=	MilkdropWaveform.cpp PerPixelMesh.cpp Pipeline.cpp Renderer.cpp ShaderEngine.cpp \
			UserTexture.cpp Waveform.cpp Filters.cpp PipelineContext.cpp Renderable.cpp \
			BeatDetect.cpp Shader.cpp TextureManager.cpp VideoEcho.cpp RenderItemDistanceMetric.cpp \
			RenderItemMatcher.cpp FBO.cpp
PM_MD	:=	BuiltinFuncs.cpp Func.cpp MilkdropPreset.cpp PresetFrameIO.cpp CustomShape.cpp Eval.cpp \
			MilkdropPresetFactory.cpp PerPixelEqn.cpp BuiltinParams.cpp InitCond.cpp Parser.cpp \
			CustomWave.cpp Expr.cpp PerPointEqn.cpp Param.cpp PerFrameEqn.cpp IdlePreset.cpp

OBJS	:=	$(addprefix $(OBJDIR)/pm/,$(PM_TOP:.cpp=.o)) \
			$(addprefix $(OBJDIR)/pm/Renderer/,$(PM_REN:.cpp=.o)) \
			$(addprefix $(OBJDIR)/pm/MilkdropPresetFactory/,$(PM_MD:.cpp=.o)) \
			$(OBJDIR)/softgl.o $(OBJDIR)/pmsoft.o $(OBJDIR)/presets_blob.o


.DEFAULT_GOAL := all
ifeq ($(HOST),)
all: $(LIB)
else
all: $(LIB) test_main
endif

$(LIB): $(OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	$(AR) rcs $@ $^

test_main: test_main.c $(LIB)
	$(CC) $(CFLAGS_) -Iinclude -o $@ $< $(LIB) -lstdc++ -lm

$(OBJDIR)/pm/%.o: projectm/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_) -c $< -o $@

$(OBJDIR)/softgl.o: softgl/src/softgl.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_) -c $< -o $@

$(OBJDIR)/pmsoft.o: pmsoft.cpp include/pmsoft.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_) -c $< -o $@

# presets.bin holds the bundled presets; regenerate it with tools/pack-presets.py after changing presets/.
$(OBJDIR)/presets_blob.o: presets_blob.c presets.bin
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_) -DPRESETS_BIN='"$(CURDIR)/presets.bin"' -c $< -o $@

clean:
	rm -rf build build-host lib test_main

.PHONY: all clean
