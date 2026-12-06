# Tool macros
CC ?= gcc
CXX ?= g++

# Settings
NAME = app
BUILD_PATH = ./build

HOST_SOURCES = $(addprefix host/,main.cpp commands.cpp haptic_link.cpp keyboard_input.cpp microphone.cpp audio_filter.cpp audio_inference.cpp speaker_feedback.cpp)

CFLAGS += -I. -Ihost -Itools -IEdgeImpulse-AI-Model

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
CSOURCES += $(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/TransformFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/CommonTables/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/BasicMathFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/ComplexMathFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/FastMathFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/SupportFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/MatrixFunctions/*.c) \
			$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/Source/StatisticsFunctions/*.c)

# Include C++ source code for required libraries
CXXSOURCES += 	$(wildcard EdgeImpulse-AI-Model/tflite-model/*.cpp) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/dsp/kissfft/*.cpp) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/dsp/dct/*.cpp) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/dsp/memory.cpp) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/porting/posix/*.c*) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/porting/mingw32/*.c*)
CCSOURCES +=

# Use LiteRT (previously Tensorflow Lite) for Microcontrollers (TFLM)
CFLAGS += -DTF_LITE_DISABLE_X86_NEON=1
CSOURCES +=	EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/c/common.c
CCSOURCES +=	$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/kernels/*.cc) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/kernels/internal/*.cc) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/micro/kernels/*.cc) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/micro/*.cc) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/micro/memory_planner/*.cc) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/tensorflow/lite/core/api/*.cc)

# Include CMSIS-NN if compiling for an Arm target that supports it
ifeq (${CMSIS_NN}, 1)

	# Include CMSIS-NN and CMSIS-DSP header files
	CFLAGS += -IEdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Include/
	CFLAGS += -IEdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/DSP/PrivateInclude/

	# C and C++ compiler flags for CMSIS-NN and CMSIS-DSP
	CFLAGS += -Wno-unknown-attributes 					# Disable warnings about unknown attributes
	CFLAGS += -DEI_CLASSIFIER_TFLITE_ENABLE_CMSIS_NN=1	# Use CMSIS-NN functions in the SDK
	CFLAGS += -D__ARM_FEATURE_DSP=1 					# Enable CMSIS-DSP optimized features
	CFLAGS += -D__GNUC_PYTHON__=1						# Enable CMSIS-DSP intrisics (non-C features)

	# Include C source code for required CMSIS libraries
	CSOURCES += $(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/ActivationFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/BasicMathFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/ConcatenationFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/ConvolutionFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/FullyConnectedFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/NNSupportFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/PoolingFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/ReshapeFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/SoftmaxFunctions/*.c) \
				$(wildcard EdgeImpulse-AI-Model/edge-impulse-sdk/CMSIS/NN/Source/SVDFunctions/*.c)
endif

# Mirror source paths under BUILD_PATH, keeping the source extension to avoid object-name collisions.
OBJECT_PATH = $(BUILD_PATH)/obj
objects = $(addprefix $(OBJECT_PATH)/,$(addsuffix .o,$(1)))

MODEL_OBJECTS := $(call objects,$(CSOURCES) $(CXXSOURCES) $(CCSOURCES))
HOST_OBJECTS := $(call objects,$(HOST_SOURCES))
RECORDER_OBJECTS := $(call objects,tools/record_mic.cpp tools/wav_recording.cpp host/microphone.cpp host/audio_filter.cpp)  # NEW: added host/audio_filter.cpp
REPLAY_OBJECTS := $(call objects,tools/replay_audio.cpp host/audio_inference.cpp host/microphone.cpp host/audio_filter.cpp)  # NEW: added host/audio_filter.cpp
TEST_SOURCES := tests/test_audio_inference.cpp tests/test_microphone_stream.cpp tests/test_commands.cpp tests/test_haptics.cpp tests/test_audio_filter.cpp  # NEW: added tests/test_audio_filter.cpp
TEST_OBJECTS := $(call objects,$(TEST_SOURCES))

# These unit tests also compile their implementation files with assertions enabled.
COMMANDS_TEST_SUPPORT := $(OBJECT_PATH)/tests/commands.cpp.o
HAPTICS_TEST_SUPPORT := $(OBJECT_PATH)/tests/haptic_link.cpp.o
OBJECTS := $(sort $(MODEL_OBJECTS) $(HOST_OBJECTS) $(RECORDER_OBJECTS) $(REPLAY_OBJECTS) $(TEST_OBJECTS) $(COMMANDS_TEST_SUPPORT) $(HAPTICS_TEST_SUPPORT))
DEPENDENCIES := $(OBJECTS:.o=.d)
DIRECTORIES := $(sort $(BUILD_PATH) $(patsubst %/,%,$(dir $(OBJECTS))))

ifeq ($(OS), Windows_NT)
EXE_EXT := .exe
else ifeq ($(shell uname -s), Linux)
RECORDER_FLAGS := -pthread
RECORDER_LIBS := -ldl -lm
endif

APP := $(BUILD_PATH)/$(NAME)$(EXE_EXT)
RECORDER := $(BUILD_PATH)/record_mic$(EXE_EXT)
REPLAY := $(BUILD_PATH)/replay_audio$(EXE_EXT)
AUDIO_TEST := $(BUILD_PATH)/test_audio_inference$(EXE_EXT)
MICROPHONE_TEST := $(BUILD_PATH)/test_microphone_stream$(EXE_EXT)
COMMANDS_TEST := $(BUILD_PATH)/test_commands.exe
HAPTICS_TEST := $(BUILD_PATH)/test_haptics.exe
AUDIO_FILTER_TEST := $(BUILD_PATH)/test_audio_filter$(EXE_EXT)  # NEW
EXECUTABLES := $(APP) $(RECORDER) $(REPLAY) $(AUDIO_TEST) $(MICROPHONE_TEST) $(COMMANDS_TEST) $(HAPTICS_TEST) $(AUDIO_FILTER_TEST)  # NEW: added $(AUDIO_FILTER_TEST)
MODEL_EXECUTABLES := $(APP) $(REPLAY) $(AUDIO_TEST) $(MICROPHONE_TEST)

.DEFAULT_GOAL := all
.PHONY: all app record_mic replay_audio test_audio_inference test_microphone_stream test_commands test_haptics test_audio_filter clean  # NEW: added test_audio_filter

all: app
app: $(APP)
record_mic: $(RECORDER)
replay_audio: $(REPLAY)

test_audio_inference: $(AUDIO_TEST)
	$(AUDIO_TEST)

test_microphone_stream: $(MICROPHONE_TEST)
	$(MICROPHONE_TEST)

test_commands: $(COMMANDS_TEST)
	$(COMMANDS_TEST)

test_haptics: $(HAPTICS_TEST)
	$(HAPTICS_TEST)

# NEW: run target for the filter unit test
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
$(TEST_OBJECTS) $(COMMANDS_TEST_SUPPORT) $(HAPTICS_TEST_SUPPORT): private CXX_COMPILE_FLAGS += -UNDEBUG
$(call objects,tests/test_microphone_stream.cpp): private CXX_COMPILE_FLAGS += $(RECORDER_FLAGS)

$(OBJECT_PATH)/%.c.o: %.c | $$(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(OBJECT_PATH)/%.cc.o: %.cc | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(OBJECT_PATH)/%.cpp.o: %.cpp | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(COMMANDS_TEST_SUPPORT): host/commands.cpp | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(HAPTICS_TEST_SUPPORT): host/haptic_link.cpp | $$(@D)
	$(CXX) $(CXX_COMPILE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@"

$(APP): $(HOST_OBJECTS) $(MODEL_OBJECTS)
$(RECORDER): $(RECORDER_OBJECTS)
$(REPLAY): $(REPLAY_OBJECTS) $(MODEL_OBJECTS)
$(AUDIO_TEST): $(call objects,tests/test_audio_inference.cpp) $(MODEL_OBJECTS)
# This test includes the app and microphone implementation and supplies device and speaker stubs.
$(MICROPHONE_TEST): $(call objects,tests/test_microphone_stream.cpp tools/wav_recording.cpp host/audio_filter.cpp host/audio_inference.cpp host/keyboard_input.cpp host/commands.cpp host/haptic_link.cpp) $(MODEL_OBJECTS)
$(COMMANDS_TEST): $(call objects,tests/test_commands.cpp) $(COMMANDS_TEST_SUPPORT)
$(HAPTICS_TEST): $(call objects,tests/test_haptics.cpp) $(HAPTICS_TEST_SUPPORT)
$(AUDIO_FILTER_TEST): $(call objects,tests/test_audio_filter.cpp host/audio_filter.cpp)  # NEW

$(APP) $(REPLAY) $(MICROPHONE_TEST): private AUDIO_LINK_FLAGS = $(RECORDER_FLAGS) $(RECORDER_LIBS)

$(MODEL_EXECUTABLES): | $(BUILD_PATH)
ifeq ($(OS), Windows_NT)
	$(file >$@.rsp,$^)
	$(CXX) @"$@.rsp" -o "$@" $(LDFLAGS) $(AUDIO_LINK_FLAGS)
RESPONSE_FILES := $(addsuffix .rsp,$(MODEL_EXECUTABLES))
else
	$(CXX) $^ -o "$@" $(LDFLAGS) $(AUDIO_LINK_FLAGS)
endif

$(RECORDER): | $(BUILD_PATH)
	$(CXX) $(RECORDER_FLAGS) $^ -o "$@" $(RECORDER_LIBS)

$(COMMANDS_TEST) $(HAPTICS_TEST) $(AUDIO_FILTER_TEST): | $(BUILD_PATH)  # NEW: added $(AUDIO_FILTER_TEST)
	$(CXX) $(CFLAGS) $(CXXFLAGS) -UNDEBUG $^ -o "$@"

# Remove only known outputs. A manifest keeps the Windows command below cmd.exe's length limit.
clean:
ifeq ($(OS), Windows_NT)
	$(if $(wildcard $(BUILD_PATH)/.),$(file >$(BUILD_PATH)/clean_outputs.rsp)$(foreach output,$(OBJECTS) $(DEPENDENCIES) $(EXECUTABLES) $(RESPONSE_FILES),$(file >>$(BUILD_PATH)/clean_outputs.rsp,$(subst /,\,$(output)))))
	@if exist "$(subst /,\,$(BUILD_PATH)/clean_outputs.rsp)" for /F "usebackq delims=" %%F in ("$(subst /,\,$(BUILD_PATH)/clean_outputs.rsp)") do @if exist "%%F" (del /Q "%%F" & if exist "%%F" exit /b 1)
	@if exist "$(subst /,\,$(BUILD_PATH)/clean_outputs.rsp)" del /Q "$(subst /,\,$(BUILD_PATH)/clean_outputs.rsp)"
else
	rm -f $(OBJECTS)
	rm -f $(DEPENDENCIES)
	rm -f $(EXECUTABLES)
endif

-include $(DEPENDENCIES)