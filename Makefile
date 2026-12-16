.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitPro")
endif

export DEVKITPPC ?= $(DEVKITPRO)/devkitPPC
export WUT_ROOT ?= $(DEVKITPRO)/wut

# wut_rules reads these when it is included, so they must come first.
APP_NAME		:=	GodModeU
APP_SHORTNAME	:=	GodModeU
APP_AUTHOR		:=	quatric
APP_ICON		:=	$(CURDIR)/data/icon.png
APP_TV_SPLASH	:=	$(CURDIR)/data/tv-splash.png
APP_DRC_SPLASH	:=	$(CURDIR)/data/drc-splash.png

include $(WUT_ROOT)/share/wut_rules

TARGET		:=	GodModeU
BUILD		:=	build
UNARR		:=	source/unarr source/unarr/common source/unarr/zip source/unarr/rar source/unarr/_7z source/unarr/lzmasdk
SOURCES		:=	source source/rfl source/miikit/ffl source/wiiu source/wiiufmt source/mobiclip source/zstd source/ajpg libwiiuir/source $(UNARR)
DATA		:=	res
# source/compat holds the few libogc header names the shared GodModeWii code includes, mapped onto
# Cafe OS (source/wiiu does the work behind them).
INCLUDES	:=	source source/compat source/wiiu source/wiiufmt source/mobiclip source/zstd source/ajpg $(UNARR)

# libwiiuinput: every controller, pen tablets / uDraw (drawing) and microphones (voice memos).
CFLAGS	= -g -O2 -Wall -Wno-unused-function $(MACHDEP) $(INCLUDE) -D__WIIU__ -DGMU -DMII_NO_OGC -DHAVE_7Z -DHAVE_TABLET -DHAVE_MIC
CXXFLAGS	=	$(CFLAGS) -std=gnu++17 -fno-exceptions -fno-rtti
LDFLAGS	=	-g $(RPXSPECS) $(MACHDEP) -Wl,-Map,$(notdir $*.map)

# libmocha (C++, so libstdc++), libdvm (FAT32 / exFAT), libntfs and lwext4 come from scripts/build_lib*.sh.
# whb, coreinit, vpad, padscore, sndcore2, nsysnet, nn::ac, mcp and the FSA devoptab all live in libwut.
LIBS	:=	-lpm4 -lcafeglsl -linput-wiiu -lext4 -lntfs -ldvm -lmocha -lpng16 -ljpeg -lwebp -lsharpyuv -lvorbisidec -logg -lbz2 -lz -lstdc++ -lwiiuupdate -lwut -lm
# M4A (AAC) playback: only when devkitPro's ppc-faad2 is installed (dkp-pacman -S ppc-faad2)
ifneq ($(wildcard $(DEVKITPRO)/portlibs/ppc/lib/libfaad.a),)
LIBS	:=	-lfaad $(LIBS)
endif
LIBDIRS	:=	$(CURDIR)/libwiiuinput $(CURDIR)/libwiiuupdate $(CURDIR)/libpm4 $(CURDIR)/libpm4/cafeglsl $(CURDIR)/libwiiuir $(CURDIR)/portlibs/mocha $(CURDIR)/portlibs/dvm \
			$(CURDIR)/portlibs/ntfs $(CURDIR)/portlibs/ext4 $(PORTLIBS) $(WUT_ROOT)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
					$(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
sFILES		:=
SFILES		:=
BINFILES	:=	gmsf2.bin sfx.bin tivo.bin pmic_firm.bin

export LD	:=	$(CC)
export OFILES	:=	$(addsuffix .o,$(BINFILES)) \
					$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) \
					$(sFILES:.s=.o) $(SFILES:.S=.o)
export INCLUDE	:=	$(foreach dir,$(INCLUDES), -iquote $(CURDIR)/$(dir)) \
					-I$(CURDIR)/source/compat \
					$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
					-I$(CURDIR)/$(BUILD)
export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean all libwiiuinput-lib libwiiuupdate-lib libpm4-lib
.DEFAULT_GOAL := all

all: $(BUILD)
	@$(MAKE) --no-print-directory $(TARGET).wuhb

$(BUILD): libwiiuinput-lib libwiiuupdate-lib libpm4-lib
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

# The controller library, built with its default options (GameCube adapter, USB pads, tablets,
# microphones). The Wii Speak firmware is linked into GodModeU itself (res/pmic_firm.bin).
libwiiuinput-lib:
	@$(MAKE) --no-print-directory -C libwiiuinput PMIC_FIRM=none

# The self-update library (HTTPS check of GitHub releases and in-place install).
libwiiuupdate-lib:
	@$(MAKE) --no-print-directory -C libwiiuupdate

# projectM (MilkDrop presets) on the CPU, for the music player's MilkDrop visualizer: old C++, so its own flags.
# Not linked on this branch (dev/jaxi-projectm4), which tries projectM 4 on the GPU instead (libpm4).
libpmsoft-lib:
	@$(MAKE) --no-print-directory -C libpmsoft

# projectM 4 with the presets' shaders, on the GPU through gx2gl and CafeGLSL (libpm4/README.md).
# CafeGLSL is a prebuilt library: scripts/fetch_cafeglsl.sh downloads it into libpm4/cafeglsl.
libpm4-lib:
	@[ -f libpm4/cafeglsl/lib/libcafeglsl.a ] || sh scripts/fetch_cafeglsl.sh
	@$(MAKE) --no-print-directory -C libpm4

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).rpx $(TARGET).wuhb $(TARGET).rpx.map $(TARGET).lst $(TARGET).map

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).rpx: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)

# The video decoders run at -O3, as in wii-mobiclip-player.
MOBICLIP_O := $(patsubst %.c,%.o,$(notdir $(wildcard $(OUTPUT:$(TARGET)=)source/mobiclip/*.c)))
$(MOBICLIP_O): CFLAGS += -O3

midisynth.o: gmsf2_bin.h
sfx.o: sfx_bin.h tivo_bin.h
memo.o: pmic_firm_bin.h

%.bin.o %_bin.h : %.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
