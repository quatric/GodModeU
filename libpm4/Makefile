# libpm4: projectM 4 (MilkDrop presets with their shaders, LGPL 2.1) drawn on the Wii U's GPU through gx2gl
# (OpenGL 3.3 on GX2, MIT), with CafeGLSL (MIT, built on Mesa) compiling the shaders on the console. An
# experiment beside libpmsoft, which draws projectM 2.0.1 on the CPU. See README.md.
#
# make             builds lib/libpm4.a with devkitPPC for wut. CafeGLSL is not built here: run
#                  ../scripts/fetch_cafeglsl.sh first, which puts its release in cafeglsl/ (the app links
#                  cafeglsl/lib/libcafeglsl.a after libpm4.a).
# make HOST=1      builds lib/libpm4-host.a (projectM and its parts only, no gx2gl) with the system's gcc, to
#                  check the projectM part builds.
#
# presets/ holds the presets built in: 150 picked at random from the Cream of the Crop pack, 15 from each
# folder, all with shaders. tools/pack-presets.py packs them into presets.bin, committed so the build needs no
# Python. projectm/generated/ holds the files projectM's CMake would generate, and
# gx2gl/generated/gx2gl_proc_table.inc the one gx2gl's would (tools/gen-proc-table.py).

ifeq ($(HOST),)
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitPro")
endif
include $(DEVKITPRO)/wut/share/wut_rules
ARCH	:=	$(MACHDEP) -D__WIIU__ -D__WUT__ -I$(DEVKITPRO)/wut/include -ffunction-sections -fdata-sections
LIB		:=	lib/libpm4.a
OBJDIR	:=	build
else
CC		?=	gcc
CXX		?=	g++
AR		?=	ar
ARCH	:=
LIB		:=	lib/libpm4-host.a
OBJDIR	:=	build-host
endif

OPT		?=	-O2
CAFEGLSL ?=	$(CURDIR)/cafeglsl

PM		:=	projectm
PMV		:=	$(PM)/vendor
PMDEFS	:=	-DNDEBUG -DPROJECTM_STATIC_DEFINE -DPROJECTM_CXX_STATIC_DEFINE -DDATADIR_PATH='""' -DPRJM_F_SIZE=8 -DSTBI_NO_THREAD_LOCALS
PMINC	:=	-I$(PM)/generated -I$(PM)/api/include -I$(PM) -I$(PM)/libprojectM -I$(PM)/libprojectM/MilkdropPreset \
			-I$(PM)/libprojectM/Renderer -I$(PM)/libprojectM/UserSprites -I$(PMV) -I$(PMV)/glad/include \
			-I$(PMV)/hlslparser/src -I$(PMV)/stb_image -I$(PMV)/projectm-eval -I$(PMV)/projectm-eval/projectm-eval/api
ifeq ($(HOST),)
PMINC	+=	-Ishim
endif
CFLAGS_	:=	$(OPT) $(ARCH) -std=gnu99 -Wall -Wno-unused-function $(PMDEFS) $(PMINC)
CXXFLAGS_ :=	$(OPT) $(ARCH) -std=gnu++17 -Wno-deprecated-declarations -include config.h $(PMDEFS) $(PMINC)

PM_SRC	:=	$(shell cd $(PM) && find libprojectM -name '*.cpp' ! -name StaticLibDummy.cpp \
			! -name DynamicLibrary_win32.cpp ! -name DynamicLibrary_emscripten.cpp | sort)
PM_GEN	:=	MilkdropStaticShaders.cpp
VENDOR_C :=	glad/src/gl.c stb_image/stb_image.c stb_image/image_DXT.c stb_image/wfETC.c \
			projectm-eval/projectm-eval/CompileContext.c projectm-eval/projectm-eval/Compiler.c \
			projectm-eval/projectm-eval/CompilerFunctions.c projectm-eval/projectm-eval/ExpressionTree.c \
			projectm-eval/projectm-eval/MemoryBuffer.c projectm-eval/projectm-eval/Scanner.c \
			projectm-eval/projectm-eval/TreeFunctions.c projectm-eval/projectm-eval/TreeVariables.c \
			projectm-eval/projectm-eval/api/projectm-eval.c
VENDOR_CXX :=	hlslparser/src/CodeWriter.cpp hlslparser/src/Engine.cpp hlslparser/src/GLSLGenerator.cpp \
			hlslparser/src/HLSLParser.cpp hlslparser/src/HLSLTokenizer.cpp hlslparser/src/HLSLTree.cpp

OBJS	:=	$(addprefix $(OBJDIR)/pm/,$(PM_SRC:.cpp=.o)) \
			$(addprefix $(OBJDIR)/gen/,$(PM_GEN:.cpp=.o)) \
			$(addprefix $(OBJDIR)/vendor/,$(VENDOR_C:.c=.o)) \
			$(addprefix $(OBJDIR)/vendor/,$(VENDOR_CXX:.cpp=.o))

ifeq ($(HOST),)
# gx2gl, as its CMakeLists.txt builds it (gnu++17, the default of devkitPPC's GCC), with the static CafeGLSL
GX2GL_SRC :=	$(shell cd gx2gl/src && find . -name '*.cpp' ! -name main.cpp | sed 's|^\./||' | sort)
# -include type_traits: gx2gl includes wut headers inside extern "C" blocks, and wut_types.h includes
# <type_traits> for C++ (templates can't have C linkage), so it is included first, outside them.
GX2GLFLAGS :=	$(OPT) $(ARCH) -std=gnu++17 -include type_traits -Igx2gl/include -Igx2gl/src -Igx2gl/generated \
			-DGX2GL_CAFEGLSL_STATIC=1
OBJS	+=	$(addprefix $(OBJDIR)/gx2gl/,$(GX2GL_SRC:.cpp=.o)) \
			$(OBJDIR)/whb_gfx_shim.o $(OBJDIR)/pm4.o $(OBJDIR)/presets_blob.o
endif

.DEFAULT_GOAL := all
all: $(LIB)

# projectm-eval's Compiler.c and Scanner.c are already generated: never remake them from the .y and .l
%.c: %.y
%.c: %.l

$(LIB): $(OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	$(AR) rcs $@ $^

$(OBJDIR)/pm/%.o: $(PM)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_) -c $< -o $@

$(OBJDIR)/gen/%.o: $(PM)/generated/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_) -c $< -o $@

$(OBJDIR)/vendor/%.o: $(PMV)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_) -c $< -o $@

$(OBJDIR)/vendor/%.o: $(PMV)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_) -c $< -o $@

$(OBJDIR)/gx2gl/%.o: gx2gl/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(GX2GLFLAGS) -c $< -o $@

# only this file sees CafeGLSL's headers (its gfd.h would hide wut's libgfd one), as in gx2gl's CMakeLists.txt
$(OBJDIR)/gx2gl/core/gx2gl_cafeglsl.o: gx2gl/src/core/gx2gl_cafeglsl.cpp $(CAFEGLSL)/include/cafeglsl/CafeGLSLCompiler.h
	@mkdir -p $(dir $@)
	$(CXX) $(GX2GLFLAGS) -I$(CAFEGLSL)/include/cafeglsl -c $< -o $@

$(OBJDIR)/whb_gfx_shim.o: shim/whb_gfx_shim.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(ARCH) -std=gnu99 -Wall -c $< -o $@

$(OBJDIR)/pm4.o: pm4.cpp include/pm4.h
	@mkdir -p $(dir $@)
	$(CXX) $(OPT) $(ARCH) -std=gnu++17 -Wall -Iinclude -Igx2gl/include $(PMDEFS) -I$(PM)/generated -I$(PM)/api/include \
		-c $< -o $@

# presets.bin holds the built-in presets; regenerate it with tools/pack-presets.py after changing presets/.
$(OBJDIR)/presets_blob.o: presets_blob.c presets.bin
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(ARCH) -DPRESETS_BIN='"$(CURDIR)/presets.bin"' -c $< -o $@

$(CAFEGLSL)/include/cafeglsl/CafeGLSLCompiler.h:
	$(error "CafeGLSL is missing: run scripts/fetch_cafeglsl.sh")

clean:
	rm -rf build build-host lib

.PHONY: all clean
