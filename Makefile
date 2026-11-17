# DS-DAW 2 — SoundFont channel rack + mixer.
#
#   make            build ./ds-daw2 (parallel: make -j$(nproc))
#   make run        build and run
#   make clean      remove app objects (keeps the vendor libraries)
#   make distclean  remove everything that was built
#
# Needs: g++ (C++17), pkg-config, glfw3, freetype2, alsa.

CXX      ?= g++
CC       ?= gcc
BUILD    := build
TARGET   := ds-daw2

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

# Geonkick's DSP (GPL-3), the Drum Synth's engine: plain C, its worker thread renders the sounds
GKICK    := vendor/geonkick-main/src/dsp/src
GKICK_SRC := $(addprefix $(GKICK)/,humanizer.c audio_output.c distortion.c envelope.c filter.c geonkick.c gkick_audio.c \
             mixer.c gkick_buffer.c ring_buffer.c gkick_log.c oscillator.c synthesizer.c worker.c)
GKICK_OBJ := $(GKICK_SRC:%.c=$(BUILD)/%.o)
# no -ffast-math: Geonkick needs NaN checks
GKICK_FLAGS := -std=gnu11 $(OPT) -MMD -MP -I$(GKICK) -I$(GKICK)/quamplex_dsp_tools -DGEONKICK_OS_GNU \
               -DGEONKICK_VERSION_HEX=0x030901 -DGEONKICK_VERSION_STR='"3.9.1"' -DGKICK_LIB_LOG_LEVEL_ERROR

LIB_RML  := $(BUILD)/librmlui.a
LIB_NVG  := $(BUILD)/libnanovgx2.a

# ---------------------------------------------------------------- rules
.PHONY: all run clean distclean
all: $(TARGET)

$(TARGET): $(APP_OBJ) $(DEX_OBJ) $(GKICK_OBJ) $(LIB_RML) $(LIB_NVG)
	$(CXX) -o $@ $(APP_OBJ) $(DEX_OBJ) $(GKICK_OBJ) $(LIB_RML) $(LIB_NVG) $(LDLIBS)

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

$(BUILD)/$(GKICK)/%.o: $(GKICK)/%.c
	@mkdir -p $(@D)
	@echo "  CC   $<"
	@$(CC) $(GKICK_FLAGS) -w -c $< -o $@
$(BUILD)/src/audio/DrumSynth.o: CXXFLAGS += -I$(GKICK) -DGEONKICK_OS_GNU -DGEONKICK_VERSION_HEX=0x030901 -DGEONKICK_VERSION_STR='"3.9.1"'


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

run: $(TARGET)
	./$(TARGET)

clean:
	rm -rf $(BUILD)/src $(BUILD)/$(RMLUI)/Backends $(TARGET)

distclean:
	rm -rf $(BUILD) $(TARGET)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
