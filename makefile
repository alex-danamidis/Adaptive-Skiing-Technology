# Tool macros
CC ?= gcc
CXX ?= g++

# Settings
NAME = app
DEFAULT_BUILD_PATH := ./build
BUILD_PATH ?= $(DEFAULT_BUILD_PATH)
MODEL ?= 1

ifeq ($(MODEL),1)
MODEL_DIR := EdgeImpulse-AI-Model
else ifeq ($(MODEL),2)
MODEL_DIR := EdgeImpulse-AI-ModelV2
else
$(error Invalid MODEL '$(MODEL)'. Use MODEL=1 or MODEL=2)
endif

OUTPUT_PATH := $(BUILD_PATH)/model$(MODEL)
OBJECT_PATH := $(OUTPUT_PATH)/obj
ifeq ($(MODEL),1)
ifeq ($(abspath $(BUILD_PATH)),$(abspath $(DEFAULT_BUILD_PATH)))
OUTPUT_PATH := $(BUILD_PATH)
OBJECT_PATH := $(OUTPUT_PATH)/obj/model1
endif
endif

HOST_SOURCES = $(addprefix host/,main.cpp commands.cpp haptic_link.cpp keyboard_input.cpp microphone.cpp audio_filter.cpp audio_inference.cpp speaker_feedback.cpp)

CFLAGS += -I. -Ihost -Itools -I$(MODEL_DIR)

# C and C++ Compiler flags
CFLAGS += -Wall						# Include all warnings
CFLAGS += -g						# Generate GDB debugger information
CFLAGS += -Wno-strict-aliasing		# Disable warnings about strict aliasing
CFLAGS += -Os						# Optimize for size
CFLAGS += -DNDEBUG					# Disable assert() macro
CFLAGS += -DEI_CLASSIFIER_ENABLE_DETECTION_POSTPROCESS_OP	# Add TFLite_Detection_PostProcess operation

# C++ only compiler flags
CXXFLAGS += -std=c++17				# Use C++17 standard

# Linker flags
LDFLAGS += -lm 						# Link to math.h
LDFLAGS += -lstdc++					# Link to stdc++.h

# Include C source code for required libraries
CSOURCES += $(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/TransformFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/CommonTables/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/BasicMathFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/ComplexMathFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/FastMathFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/SupportFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/MatrixFunctions/*.c) \
			$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/Source/StatisticsFunctions/*.c)

# Include C++ source code for required libraries
CXXSOURCES += 	$(wildcard $(MODEL_DIR)/tflite-model/*.cpp) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/dsp/kissfft/*.cpp) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/dsp/dct/*.cpp) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/dsp/memory.cpp) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/porting/posix/*.c*) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/porting/mingw32/*.c*)
CCSOURCES +=

# Use LiteRT (previously Tensorflow Lite) for Microcontrollers (TFLM)
CFLAGS += -DTF_LITE_DISABLE_X86_NEON=1
CSOURCES +=	$(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/c/common.c
CCSOURCES +=	$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/kernels/*.cc) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/kernels/internal/*.cc) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/micro/kernels/*.cc) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/micro/*.cc) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/micro/memory_planner/*.cc) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/tensorflow/lite/core/api/*.cc)

# Include CMSIS-NN if compiling for an Arm target that supports it
ifeq (${CMSIS_NN}, 1)

	# Include CMSIS-NN and CMSIS-DSP header files
	CFLAGS += -I$(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Include/
	CFLAGS += -I$(MODEL_DIR)/edge-impulse-sdk/CMSIS/DSP/PrivateInclude/

	# C and C++ compiler flags for CMSIS-NN and CMSIS-DSP
	CFLAGS += -Wno-unknown-attributes 					# Disable warnings about unknown attributes
	CFLAGS += -DEI_CLASSIFIER_TFLITE_ENABLE_CMSIS_NN=1	# Use CMSIS-NN functions in the SDK
	CFLAGS += -D__ARM_FEATURE_DSP=1 					# Enable CMSIS-DSP optimized features
	CFLAGS += -D__GNUC_PYTHON__=1						# Enable CMSIS-DSP intrisics (non-C features)

	# Include C source code for required CMSIS libraries
	CSOURCES += $(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/ActivationFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/BasicMathFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/ConcatenationFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/ConvolutionFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/FullyConnectedFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/NNSupportFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/PoolingFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/ReshapeFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/SoftmaxFunctions/*.c) \
				$(wildcard $(MODEL_DIR)/edge-impulse-sdk/CMSIS/NN/Source/SVDFunctions/*.c)
endif

# Mirror source paths under OBJECT_PATH and retain the source extension.
objects = $(addprefix $(OBJECT_PATH)/,$(addsuffix .o,$(1)))

MODEL_OBJECTS := $(call objects,$(CSOURCES) $(CXXSOURCES) $(CCSOURCES))
HOST_OBJECTS := $(call objects,$(HOST_SOURCES))
RECORDER_OBJECTS := $(call objects,tools/record_mic.cpp tools/wav_recording.cpp host/microphone.cpp host/audio_filter.cpp)
REPLAY_OBJECTS := $(call objects,tools/replay_audio.cpp host/audio_inference.cpp host/microphone.cpp host/audio_filter.cpp)
TEST_SOURCES := tests/test_audio_inference.cpp tests/test_microphone_stream.cpp tests/test_commands.cpp tests/test_haptics.cpp tests/test_audio_filter.cpp
TEST_OBJECTS := $(call objects,$(TEST_SOURCES))

OBJECTS := $(sort $(MODEL_OBJECTS) $(HOST_OBJECTS) $(RECORDER_OBJECTS) $(REPLAY_OBJECTS) $(TEST_OBJECTS))
DEPENDENCIES := $(OBJECTS:.o=.d)
DIRECTORIES := $(sort $(OUTPUT_PATH) $(patsubst %/,%,$(dir $(OBJECTS))))

ifeq ($(OS), Windows_NT)
EXE_EXT := .exe
else ifeq ($(shell uname -s), Linux)
RECORDER_FLAGS := -pthread
RECORDER_LIBS := -ldl -lm
endif

APP := $(OUTPUT_PATH)/$(NAME)$(EXE_EXT)
RECORDER := $(OUTPUT_PATH)/record_mic$(EXE_EXT)
REPLAY := $(OUTPUT_PATH)/replay_audio$(EXE_EXT)
AUDIO_TEST := $(OUTPUT_PATH)/test_audio_inference$(EXE_EXT)
MICROPHONE_TEST := $(OUTPUT_PATH)/test_microphone_stream$(EXE_EXT)
COMMANDS_TEST := $(OUTPUT_PATH)/test_commands$(EXE_EXT)
HAPTICS_TEST := $(OUTPUT_PATH)/test_haptics$(EXE_EXT)
AUDIO_FILTER_TEST := $(OUTPUT_PATH)/test_audio_filter$(EXE_EXT)
TEST_EXECUTABLES := $(AUDIO_TEST) $(MICROPHONE_TEST) $(COMMANDS_TEST) $(HAPTICS_TEST) $(AUDIO_FILTER_TEST)
EXECUTABLES := $(APP) $(RECORDER) $(REPLAY) $(TEST_EXECUTABLES)
MODEL_EXECUTABLES := $(APP) $(REPLAY) $(AUDIO_TEST) $(MICROPHONE_TEST)

.DEFAULT_GOAL := all
HOST_TEST_TARGETS := test_audio_inference test_microphone_stream test_commands test_haptics test_audio_filter
.PHONY: all app record_mic replay_audio test $(HOST_TEST_TARGETS) clean

all: app
app: $(APP)
record_mic: $(RECORDER)
replay_audio: $(REPLAY)

test: $(TEST_EXECUTABLES)
	$(MAKE) -k $(HOST_TEST_TARGETS)

test_audio_inference: $(AUDIO_TEST)
	$(AUDIO_TEST)

test_microphone_stream: $(MICROPHONE_TEST)
	$(MICROPHONE_TEST)

test_commands: $(COMMANDS_TEST)
	$(COMMANDS_TEST)

test_haptics: $(HAPTICS_TEST)
	$(HAPTICS_TEST)

test_audio_filter: $(AUDIO_FILTER_TEST)
	$(AUDIO_FILTER_TEST)

# Order-only prerequisites let parallel builds share directories without forcing rebuilds.
.SECONDEXPANSION:
$(DIRECTORIES):
ifeq ($(OS), Windows_NT)
	@if not exist "$(subst /,\,$@)\." (mkdir "$(subst /,\,$@)" 2>nul & if not exist "$(subst /,\,$@)\." exit /b 1 & exit /b 0)
else
	@mkdir -p "$@"
endif

DEPFLAGS = -MMD -MP -MF "$(@:.o=.d)"
CXX_COMPILE_FLAGS = $(CFLAGS) $(CXXFLAGS)

$(RECORDER_OBJECTS): private CXX_COMPILE_FLAGS = $(CXXFLAGS) -I. -Ihost -Itools -Wall -g -Os $(RECORDER_FLAGS)
$(call objects,tests/test_microphone_stream.cpp): private CXX_COMPILE_FLAGS += $(RECORDER_FLAGS)

$(OBJECT_PATH)/%.c.o: %.c | $$(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(OBJECT_PATH)/%.cc.o: %.cc | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(OBJECT_PATH)/%.cpp.o: %.cpp | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(APP): $(HOST_OBJECTS) $(MODEL_OBJECTS)
$(RECORDER): $(RECORDER_OBJECTS)
$(REPLAY): $(REPLAY_OBJECTS) $(MODEL_OBJECTS)
$(AUDIO_TEST): $(call objects,tests/test_audio_inference.cpp) $(MODEL_OBJECTS)
# This test includes the app and microphone implementation and supplies device and speaker stubs.
$(MICROPHONE_TEST): $(call objects,tests/test_microphone_stream.cpp tools/wav_recording.cpp host/audio_filter.cpp host/audio_inference.cpp host/keyboard_input.cpp host/commands.cpp host/haptic_link.cpp) $(MODEL_OBJECTS)
$(COMMANDS_TEST): $(call objects,tests/test_commands.cpp) $(call objects,host/commands.cpp)
$(HAPTICS_TEST): $(call objects,tests/test_haptics.cpp) $(call objects,host/haptic_link.cpp)
$(AUDIO_FILTER_TEST): $(call objects,tests/test_audio_filter.cpp host/audio_filter.cpp)

$(APP) $(REPLAY) $(MICROPHONE_TEST): private AUDIO_LINK_FLAGS = $(RECORDER_FLAGS) $(RECORDER_LIBS)

$(MODEL_EXECUTABLES): | $(OUTPUT_PATH)
ifeq ($(OS), Windows_NT)
	$(file >$@.rsp,$^)
	$(CXX) @"$@.rsp" -o "$@" $(LDFLAGS) $(AUDIO_LINK_FLAGS)
RESPONSE_FILES := $(addsuffix .rsp,$(MODEL_EXECUTABLES))
else
	$(CXX) $^ -o "$@" $(LDFLAGS) $(AUDIO_LINK_FLAGS)
endif

$(RECORDER): | $(OUTPUT_PATH)
	$(CXX) $(RECORDER_FLAGS) $^ -o "$@" $(RECORDER_LIBS)

$(COMMANDS_TEST) $(HAPTICS_TEST) $(AUDIO_FILTER_TEST): | $(OUTPUT_PATH)
	$(CXX) $(CFLAGS) $(CXXFLAGS) $^ -o "$@"

# Remove only known outputs. A manifest keeps the Windows command below cmd.exe's length limit.
clean:
ifeq ($(OS), Windows_NT)
	$(if $(wildcard $(OUTPUT_PATH)/.),$(file >$(OUTPUT_PATH)/clean_outputs.rsp)$(foreach output,$(OBJECTS) $(DEPENDENCIES) $(EXECUTABLES) $(RESPONSE_FILES),$(file >>$(OUTPUT_PATH)/clean_outputs.rsp,$(subst /,\,$(output)))))
	@if exist "$(subst /,\,$(OUTPUT_PATH)/clean_outputs.rsp)" for /F "usebackq delims=" %%F in ("$(subst /,\,$(OUTPUT_PATH)/clean_outputs.rsp)") do @if exist "%%F" (del /Q "%%F" & if exist "%%F" exit /b 1)
	@if exist "$(subst /,\,$(OUTPUT_PATH)/clean_outputs.rsp)" del /Q "$(subst /,\,$(OUTPUT_PATH)/clean_outputs.rsp)"
else
	rm -f $(OBJECTS)
	rm -f $(DEPENDENCIES)
	rm -f $(EXECUTABLES)
endif

-include $(DEPENDENCIES)
