# turrican_switch_pc: Windows build (MSYS2 CLANG64).
#   export PATH="/c/msys64/clang64/bin:/c/msys64/usr/bin:$PATH"
#   make gen     # game code -> C (your own exefs/ in the repo root, or GAME=<folder with exefs/>)
#   make -j      # build/turrican.exe + build/turgame.dll
# Based on LAS Recomp's Makefile (MIT, see LICENSE).

comma := ,
B        := build
# One game build at a time: GAME=<folder with exefs/>, and ID=<main's build id> picks its generated code and
# library (tools/build_game.sh sets both). Without ID: generated/ and build/turgame.dll as before.
GAME     ?= .
ID       ?=
GEN      := $(if $(ID),generated/$(ID),generated)
OBJ      := $(if $(ID),$(B)/obj_$(ID),$(B)/obj)
OBJ_V2   := $(if $(ID),$(B)/obj_v2_$(ID),$(B)/obj_v2)
CC       := clang
CXX      := clang++
IMGUI    := third_party/imgui
PY       := $(firstword $(wildcard tools/venv/Scripts/python.exe) $(wildcard tools/venv/bin/python))
GENSIMD  := --simd c
GENARCH  ?= -march=x86-64-v3
# turgame_v2.dll: the same code for CPUs without AVX2 / FMA (the exe loads it there; fma becomes a libm call)
GENARCH_COMPAT := -march=x86-64-v2

GENCOMMON := -O1 -g0 -fno-strict-aliasing -Wno-return-type -Wno-unused-label -fvisibility=hidden \
            -mllvm -disable-licm-promotion -Iruntime -D_FILE_OFFSET_BITS=64
GENFLAGS := $(GENCOMMON) $(GENARCH)
OSFLAGS  := -D_FILE_OFFSET_BITS=64 -D_POSIX_THREAD_SAFE_FUNCTIONS -D_CRT_RAND_S -DWIN32_LEAN_AND_MEAN -DNOMINMAX
PATHMAP  := -ffile-prefix-map=$(CURDIR)=. -ffile-prefix-map=$(shell cygpath -m '$(CURDIR)')=.
RTFLAGS  := -O2 -g -fno-strict-aliasing -Wall -Wno-unused-function -Iruntime -Iruntime/nvn $(OSFLAGS) $(PATHMAP)
CXXFLAGS := -O2 -g -std=c++17 -I$(IMGUI) -I$(IMGUI)/backends -Iruntime -Iruntime/nvn $(PATHMAP)
UIFLAGS  := -x c++ $(OSFLAGS)

EXE      := $(B)/turrican.exe
GAMELIB  := $(B)/turgame$(if $(ID),_$(ID)).dll
GAMELIB_COMPAT := $(B)/turgame$(if $(ID),_$(ID))_v2.dll
LDFLAGS  := -fuse-ld=lld -Wl,--stack,16777216 -lSDL3 -lvulkan-1 -lws2_32 -lwinmm -lole32 -lshell32 -lcomdlg32 \
            -luuid -lshaderc_shared -lspirv-cross-c -lspirv-cross-msl -lspirv-cross-hlsl -lspirv-cross-cpp -lspirv-cross-reflect -lspirv-cross-glsl -lspirv-cross-util -lspirv-cross-core -lpthread -Wl,--export-all-symbols -Wl,--out-implib,$(B)/turrican.dll.a \
            $(if $(RELEASE),-Wl$(comma)--subsystem$(comma)windows -Wl$(comma)--strip-debug)
GAMELIB_LDFLAGS := -shared -fuse-ld=lld $(B)/turrican.dll.a

GEN_SRC  := $(strip $(wildcard $(GEN)/main/*.c) $(wildcard $(GEN)/sdk/*.c) $(wildcard $(GEN)/subsdk0/*.c))
GEN_OBJ  := $(patsubst %.c,$(OBJ)/%.o,$(patsubst $(GEN)/%,%,$(GEN_SRC))) $(OBJ)/tools/gamelib_entry.o
GEN_OBJ_COMPAT := $(patsubst $(OBJ)/%,$(OBJ_V2)/%,$(GEN_OBJ))
RT_SRC   := $(wildcard runtime/*.c) $(wildcard runtime/hle/*.c) $(wildcard runtime/services/*.c) \
            $(wildcard runtime/nvn/*.c) $(wildcard runtime/nvn/maxwell/*.c) $(wildcard runtime/nvn/gl/*.c) runtime/platform/windows.c
RT_HDRS  := $(wildcard runtime/*.h runtime/platform/*.h runtime/nvn/*.h runtime/nvn/maxwell/*.h runtime/nvn/vulkan/*.h runtime/nvn/gl/*.h \
              runtime/ui/*.h)
BACKEND_SRC := $(wildcard runtime/nvn/vulkan/*.c) $(wildcard runtime/nvn/vulkan/*.cpp)
UI_SRC   := $(wildcard runtime/ui/*.mm)
RT_OBJ   := $(patsubst runtime/%.c,$(B)/rt/%.o,$(RT_SRC))
BACKEND_OBJ := $(patsubst runtime/%.cpp,$(B)/rt/%.o,$(patsubst runtime/%.c,$(B)/rt/%.o,$(BACKEND_SRC))) \
               $(B)/rt/platform/windows_rc.o
# the Vulkan backend's entry points become vkb_* (runtime/nvn/backend_switch.c picks Vulkan or OpenGL)
$(BACKEND_OBJ): RTFLAGS += -include runtime/nvn/vulkan/vk_rename.h
$(BACKEND_OBJ): CXXFLAGS += -include runtime/nvn/vulkan/vk_rename.h
UI_OBJ   := $(patsubst runtime/%.mm,$(B)/rt/%.o,$(UI_SRC))
IMGUI_OBJ := $(addprefix $(B)/imgui/,imgui.o imgui_draw.o imgui_tables.o imgui_widgets.o imgui_impl_sdl3.o \
               imgui_impl_vulkan.o)

# what the game code library was built from: a changed generator or CPU header rebuilds it
GAMELIB_SRCS := tools/gen.py tools/lifter.py tools/analyze.py tools/nso.py tools/passes.py tools/patches.py runtime/gamelib.h \
                tools/simd_c.py runtime/cpu.h runtime/simd.h runtime/simd_fp.h
GAMELIB_ID := $(shell (cat $(GAMELIB_SRCS); echo '$(GENCOMMON)') | sha256sum | cut -c1-16)
GAMELIB_BUILD := $(shell cut -c1-16 $(GEN)/main/main_build_id.txt 2>/dev/null)
GAMELIB_FULL_ID := $(GAMELIB_ID)-$(or $(GAMELIB_BUILD),unknown)

.PHONY: all gen runtime-objs clean compat gamelib gamelibs gamelib-id
all: $(EXE) $(if $(GEN_SRC),$(GAMELIB) $(GAMELIB_COMPAT))
compat: $(GAMELIB_COMPAT)
gamelib: $(GAMELIB)
gamelibs: $(GAMELIB) $(GAMELIB_COMPAT)
gamelib-id:  # (tools/package.sh: the id the exe expects of every game library)
	@echo $(GAMELIB_ID)

gen:
	cd tools && ../$(PY) gen.py sdk ../$(GAME)/exefs/sdk 0x701A000000 ../$(GEN)/sdk --hle ../runtime/hle/hle_symbols.txt $(GENSIMD)
	cd tools && ../$(PY) gen.py subsdk0 ../$(GAME)/exefs/subsdk0 0x701B400000 ../$(GEN)/subsdk0 $(GENSIMD)
	cd tools && ../$(PY) gen.py main ../$(GAME)/exefs/main 0x7000000000 ../$(GEN)/main $(GENSIMD)

runtime-objs: $(RT_OBJ) $(BACKEND_OBJ) $(UI_OBJ)

$(OBJ)/%.o: $(GEN)/%.c runtime/cpu.h runtime/simd.h runtime/simd_fp.h
	@mkdir -p $(dir $@)
	@$(CC) $(GENFLAGS) -c $< -o $@

$(OBJ)/tools/gamelib_entry.o: tools/gamelib_entry.c $(GAMELIB_SRCS) $(wildcard $(GEN)/main/main_build_id.txt)
	@mkdir -p $(dir $@)
	$(CC) $(GENFLAGS) -DGAMELIB_ID='"$(GAMELIB_FULL_ID)"' -c $< -o $@

$(OBJ_V2)/%.o: $(GEN)/%.c runtime/cpu.h runtime/simd.h runtime/simd_fp.h
	@mkdir -p $(dir $@)
	@$(CC) $(GENCOMMON) $(GENARCH_COMPAT) -c $< -o $@

$(OBJ_V2)/tools/gamelib_entry.o: tools/gamelib_entry.c $(GAMELIB_SRCS) $(wildcard $(GEN)/main/main_build_id.txt)
	@mkdir -p $(dir $@)
	$(CC) $(GENCOMMON) $(GENARCH_COMPAT) -DGAMELIB_ID='"$(GAMELIB_FULL_ID)"' -c $< -o $@

$(B)/rt/gamelib.o: $(GAMELIB_SRCS)
$(B)/rt/gamelib.o: RTFLAGS += -DGAMELIB_ID='"$(GAMELIB_ID)"'

$(B)/rt/%.o: runtime/%.c $(RT_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(RTFLAGS) -c $< -o $@

$(B)/rt/%.o: runtime/%.cpp $(RT_HDRS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(OSFLAGS) -c $< -o $@

$(B)/rt/ui/%.o: runtime/ui/%.mm $(RT_HDRS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(UIFLAGS) -c $< -o $@

$(B)/imgui/%.o: $(IMGUI)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(B)/imgui/imgui_impl_%.o: $(IMGUI)/backends/imgui_impl_%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# SMAA (third_party/smaa, MIT) as a C string for runtime/nvn/smaa_data.c
$(B)/inc/smaa_hlsl.inc: third_party/smaa/SMAA.hlsl
	@mkdir -p $(dir $@)
	LC_ALL=C tr -d '\r' < $< | LC_ALL=C tr '\200-\377' '?' | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$$/\\n"/' > $@
$(B)/rt/nvn/smaa_data.o: $(B)/inc/smaa_hlsl.inc
$(B)/rt/nvn/smaa_data.o: RTFLAGS += -I$(B)/inc -Ithird_party/smaa/Textures

$(B)/rt/platform/windows_rc.o: runtime/platform/windows.rc docs/icon/icon.ico runtime/platform/windows.manifest
	@mkdir -p $(dir $@)
	windres -I docs/icon -I runtime/platform -i $< -o $@

$(EXE): $(RT_OBJ) $(BACKEND_OBJ) $(UI_OBJ) $(IMGUI_OBJ)
	@mkdir -p $(dir $@)link
	$(CXX) -o $(dir $@)link/$(notdir $@) $^ $(LDFLAGS)
	mv -f $(dir $@)link/$(notdir $@) $@

$(GAMELIB): $(GEN_OBJ) | $(EXE)
	$(CC) $(GAMELIB_LDFLAGS) -o $@.tmp $^
	mv -f $@.tmp $@
	echo $(GAMELIB_FULL_ID) > $@.id

$(GAMELIB_COMPAT): $(GEN_OBJ_COMPAT) | $(EXE)
	$(CC) $(GAMELIB_LDFLAGS) -o $@.tmp $^
	mv -f $@.tmp $@
	echo $(GAMELIB_FULL_ID) > $@.id

clean:
	rm -rf $(B)

# The shader preparation's variant list (runtime/nvn/shader_prep.h) as a C string
$(B)/inc/shader_variants.inc: runtime/nvn/shader_variants.txt
	@mkdir -p $(dir $@)
	(LC_ALL=C tr -d '\r' < $< | sed -e 's/\/\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$$/\n"/'; echo '""') > $@
$(B)/rt/nvn/shader_prep.o: $(B)/inc/shader_variants.inc
$(B)/rt/nvn/shader_prep.o: RTFLAGS += -I$(B)/inc -DSHADER_TRANSLATOR_ID='"$(shell cat runtime/nvn/maxwell/translate.c | sha256sum | cut -c1-12)"'
