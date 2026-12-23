# Citrux: a pattern-and-playlist DAW.
#
#   make            build ./citrux (parallel: make -j$(nproc)), optimized with debug info
#   make release    build ./citrux-release: optimized, no debug info, stripped (a few MB instead
#                   of ~120); its objects go to build-release/, so the two builds do not mix
#   make run        build and run
#   make install    build the release and install it for you: ~/.local/share/citrux (the program,
#                   assets, resources), ~/.local/bin/citrux, an applications-menu entry.
#                   For everyone: make release, then sudo make install (goes to /usr/local)
#   make uninstall  remove what make install put there (your songs in ~/Documents/citrux-files stay)
#   make clean      remove app objects (keeps the vendor libraries)
#   make distclean  remove everything that was built
#
# Needs: g++ (C++17), pkg-config, glfw3, freetype2, alsa.

CXX      ?= g++
CC       ?= gcc
BUILD    := build
TARGET   := citrux

OPT      ?= -O2 -g
PKGS     := glfw3 freetype2 alsa
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS   := $(shell pkg-config --libs $(PKGS))

RMLUI    := vendor/RmlUi
NVG      := vendor/nanovgx2

DEFS     := -DRMLUI_STATIC_LIB -DRMLUI_FONT_ENGINE_FREETYPE
INCS     := -Isrc -I$(RMLUI)/Include -I$(RMLUI)/Backends -I$(NVG)/src -Ivendor/stb -Ivendor/TinySoundFont -Ivendor

CXXFLAGS := -std=c++17 $(OPT) -MMD -MP $(DEFS) $(INCS) $(PKG_CFLAGS)
CFLAGS   := $(OPT) -MMD -MP $(DEFS) $(INCS) $(PKG_CFLAGS)
WARN     := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
LDLIBS   := $(PKG_LIBS) -lpthread -ldl -lm

# ---------------------------------------------------------------- sources
APP_CXX  := $(wildcard src/*.cpp src/ui/*.cpp src/audio/*.cpp) \
            $(RMLUI)/Backends/RmlUi_Platform_GLFW.cpp $(RMLUI)/Backends/RmlUi_Renderer_GL3.cpp
APP_C    := $(wildcard src/ui/*.c)
RML_SRC  := $(shell find $(RMLUI)/Source/Core $(RMLUI)/Source/Debugger -name '*.cpp')
NVG_SRC  := $(NVG)/src/nanovgx.c

APP_OBJ  := $(APP_CXX:%.cpp=$(BUILD)/%.o) $(APP_C:%.c=$(BUILD)/%.o)
RML_OBJ  := $(RML_SRC:%.cpp=$(BUILD)/%.o)
NVG_OBJ  := $(NVG_SRC:%.c=$(BUILD)/%.o)
# Dexed's DX7 engine (msfa: Apache 2.0; engine/: GPL 3), built as is; src/audio/dexed_compat stands in
# for the parts of Dexed it names that we do not build (JUCE logger, tuning library, MTS-ESP)
DEX      := vendor/dexed-master/source
DEX_FLAGS := -Isrc/audio/dexed_compat -I$(DEX) -I$(DEX)/msfa
# msfa counts phases and levels in int32 that wrap around on purpose: make that defined behaviour
DEX_CFLAGS := $(DEX_FLAGS) -fwrapv
DEX_SRC  := $(addprefix $(DEX)/msfa/,dx7note.cc env.cc exp2.cc fm_core.cc fm_op_kernel.cc freqlut.cc lfo.cc pitchenv.cc sin.cc porta.cpp) \
            $(DEX)/engine/EngineMkI.cpp $(DEX)/engine/EngineOpl.cpp
DEX_OBJ  := $(patsubst %,$(BUILD)/%.o,$(basename $(DEX_SRC)))

# MBROLA (AGPL-3.0), the Vocal instrument's speech engine: C, built as is behind src/audio/MbrolaGlue.c
# (its headers redefine bool; its header guard names MULTICHANNEL_MODE where the code says MULTI_CHANNEL)
MBR      := vendor/MBROLA-master
MBR_FLAGS := -std=gnu11 -D_DEFAULT_SOURCE -DLIBRARY -DMULTI_CHANNEL -DMULTICHANNEL_MODE -DROMDATABASE_INIT -include unistd.h \
            -I$(MBR)/Parser -I$(MBR)/Misc -I$(MBR)/LibMultiChannel -I$(MBR)/Engine -I$(MBR)/Database
MBR_SRC  := $(addprefix $(MBR)/,Engine/mbrola.c Engine/diphone.c Parser/phone.c Misc/audio.c Misc/g711.c Misc/vp_error.c \
            Misc/mbralloc.c Misc/common.c Database/database.c Database/database_old.c Database/diphone_info.c \
            Database/little_big.c Database/hash_tab.c Database/zstring_list.c Database/rom_handling.c \
            Database/rom_database.c LibMultiChannel/multichannel.c) src/audio/MbrolaGlue.c
MBR_OBJ  := $(MBR_SRC:%.c=$(BUILD)/mbr/%.o)

LIB_RML  := $(BUILD)/librmlui.a
LIB_NVG  := $(BUILD)/libnanovgx2.a

# ---------------------------------------------------------------- rules
.PHONY: all run clean distclean release install uninstall
all: $(TARGET)

# the build time (unix seconds) goes in at link time: the About box's version 0.<build time>
$(TARGET): $(APP_OBJ) $(DEX_OBJ) $(MBR_OBJ) $(LIB_RML) $(LIB_NVG)
	@echo "long long citrux_build_time(void) { return $$(date +%s)LL; }" > $(BUILD)/buildtime.c
	@$(CC) -c $(BUILD)/buildtime.c -o $(BUILD)/buildtime.o
	$(CXX) -o $@ $(APP_OBJ) $(BUILD)/buildtime.o $(DEX_OBJ) $(MBR_OBJ) $(LIB_RML) $(LIB_NVG) $(LDLIBS)

$(BUILD)/mbr/%.o: %.c
	@mkdir -p $(@D)
	@echo "  CC   $<"
	@$(CC) $(OPT) -MMD -MP -Isrc $(MBR_FLAGS) -w -c $< -o $@

$(LIB_RML): $(RML_OBJ)
	@rm -f $@
	@echo "  AR   $@"
	@ar rcs $@ $^

$(LIB_NVG): $(NVG_OBJ)
	@rm -f $@
	@echo "  AR   $@"
	@ar rcs $@ $^

# vendor code: quiet, no app warnings
$(BUILD)/$(RMLUI)/Source/%.o: $(RMLUI)/Source/%.cpp
	@mkdir -p $(@D)
	@echo "  CXX  $<"
	@$(CXX) $(CXXFLAGS) -w -c $< -o $@

$(BUILD)/$(DEX)/%.o: $(DEX)/%.cc
	@mkdir -p $(dir $@)
	@echo "  CXX  $<"
	@$(CXX) -std=c++17 $(OPT) -MMD -MP $(DEX_CFLAGS) -w -c $< -o $@
$(BUILD)/$(DEX)/%.o: $(DEX)/%.cpp
	@mkdir -p $(dir $@)
	@echo "  CXX  $<"
	@$(CXX) -std=c++17 $(OPT) -MMD -MP $(DEX_CFLAGS) -w -c $< -o $@
$(BUILD)/src/audio/DexedSynth.o: CXXFLAGS += $(DEX_FLAGS)
$(BUILD)/src/audio/OneSynth.o: CXXFLAGS += -std=c++20 -Ivendor/oxo_synth2/EngineCore # oxo_synth2's engine (One) needs C++20


$(BUILD)/$(NVG)/%.o: $(NVG)/%.c
	@mkdir -p $(@D)
	@echo "  CC   $<"
	@$(CC) $(CFLAGS) -w -c $< -o $@

$(BUILD)/$(RMLUI)/Backends/%.o: $(RMLUI)/Backends/%.cpp
	@mkdir -p $(@D)
	@echo "  CXX  $<"
	@$(CXX) $(CXXFLAGS) -w -c $< -o $@

# app code
$(BUILD)/src/%.o: src/%.cpp
	@mkdir -p $(@D)
	@echo "  CXX  $<"
	@$(CXX) $(CXXFLAGS) $(WARN) -DDSDAW_ROOT_DIR='"$(CURDIR)"' -c $< -o $@

$(BUILD)/src/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "  CC   $<"
	@$(CC) $(CFLAGS) -w -c $< -o $@

release:
	@$(MAKE) --no-print-directory BUILD=build-release OPT=-O2 TARGET=citrux-release citrux-release
	@if file citrux-release | grep -q "not stripped"; then strip citrux-release; fi # (only a fresh build)
	@ls -lh citrux-release | awk '{print "  " $$5 "  citrux-release"}'

run: $(TARGET)
	./$(TARGET)

# ---------------------------------------------------------------- install
# you: ~/.local; with sudo (root): /usr/local, for everyone
ifeq ($(shell id -u),0)
PREFIX   ?= /usr/local
else
PREFIX   ?= $(HOME)/.local
endif
APPDIR   := $(PREFIX)/share/citrux
install: release
	@echo "  INSTALL  $(APPDIR)"
	@mkdir -p "$(APPDIR)" "$(PREFIX)/bin" "$(PREFIX)/share/applications"
	@install -m 755 citrux-release "$(APPDIR)/citrux"
	@rm -rf "$(APPDIR)/assets" "$(APPDIR)/resources"
	@cp -r assets resources "$(APPDIR)/"
	@rm -rf "$(APPDIR)/resources/exports"
	@ln -sf "$(APPDIR)/citrux" "$(PREFIX)/bin/citrux"
	@printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Name=Citrux' \
	   'Comment=Electronic music workstation (IDM, ambient, effects)' \
	   'Exec=$(APPDIR)/citrux' 'Icon=$(APPDIR)/resources/images/lime.png' \
	   'Categories=AudioVideo;Audio;Music;' 'Terminal=false' > "$(PREFIX)/share/applications/citrux.desktop"
	@echo "  Installed. Run: citrux  (or Citrux in the applications menu)"
	@case ":$$PATH:" in *":$(PREFIX)/bin:"*) ;; *) echo "  Note: $(PREFIX)/bin is not on your PATH";; esac

uninstall:
	@if [ -f "$(APPDIR)/citrux" ]; then rm -rf "$(APPDIR)"; echo "  removed $(APPDIR)"; fi
	@rm -f "$(PREFIX)/bin/citrux" "$(PREFIX)/share/applications/citrux.desktop"
	@echo "  Uninstalled (your files in ~/Documents/citrux-files are kept)."

clean:
	rm -rf $(BUILD)/src $(BUILD)/$(RMLUI)/Backends $(TARGET)

distclean:
	rm -rf $(BUILD) $(TARGET) build-release citrux-release

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
