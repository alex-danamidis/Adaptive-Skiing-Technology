# Tool macros
CC ?= gcc
CXX ?= g++

# Settings
NAME = app
BUILD_PATH = ./build

# Location of main.cpp (must use C++ compiler for main)
CXXSOURCES = main.cpp commands.cpp haptic_link.cpp host_keyboard.cpp microphone.cpp pcm_filter.cpp audio_inference.cpp

# Search path for header files (current directory)
CFLAGS += -I.
CFLAGS += -IEdgeImpulse-AI-Model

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

# Generate names for the output object files (*.o)
COBJECTS := $(patsubst %.c,%.o,$(CSOURCES))
CXXOBJECTS := $(patsubst %.cpp,%.o,$(CXXSOURCES))
CCOBJECTS := $(patsubst %.cc,%.o,$(CCSOURCES))

# Default rule
.PHONY: all
all: app

# Compile library source code into object files
$(COBJECTS) : %.o : %.c
$(CXXOBJECTS) : %.o : %.cpp
$(CCOBJECTS) : %.o : %.cc
%.o: %.c
	$(CC) $(CFLAGS) -c $^ -o $@
%.o: %.cc
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $^ -o $@
%.o: %.cpp
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $^ -o $@

# Build target (must use C++ compiler)
.PHONY: app
app: $(COBJECTS) $(CXXOBJECTS) $(CCOBJECTS)
ifeq ($(OS), Windows_NT) # if on windows, use a response file to avoid command line length limit
	if not exist build mkdir build
	$(file >link_objects.rsp,$(COBJECTS) $(CXXOBJECTS) $(CCOBJECTS))
	$(CXX) @link_objects.rsp -o $(BUILD_PATH)/$(NAME) $(LDFLAGS) $(RECORDER_LIBS)
else
	mkdir -p $(BUILD_PATH)
	$(CXX) $(COBJECTS) $(CXXOBJECTS) $(CCOBJECTS) -o $(BUILD_PATH)/$(NAME) $(LDFLAGS) $(RECORDER_FLAGS) $(RECORDER_LIBS)
endif

# Standalone host WAV recorder shares the microphone implementation with the app.
RECORDER := $(BUILD_PATH)/record_mic
ifeq ($(OS), Windows_NT)
RECORDER := $(RECORDER).exe
else ifeq ($(shell uname -s), Linux)
RECORDER_FLAGS := -pthread
RECORDER_LIBS := -ldl -lm
endif

.PHONY: record_mic
record_mic: $(RECORDER)

$(RECORDER): tools/record_mic.o wav_recording.o microphone.o
ifeq ($(OS), Windows_NT)
	if not exist "$(BUILD_PATH)" mkdir "$(BUILD_PATH)"
else
	mkdir -p "$(BUILD_PATH)"
endif
	$(CXX) $(RECORDER_FLAGS) $^ -o $@ $(RECORDER_LIBS)

tools/record_mic.o: tools/record_mic.cpp wav_recording.h
	$(CXX) $(CXXFLAGS) -I. -Wall -g -Os $(RECORDER_FLAGS) -c $< -o $@

wav_recording.o: wav_recording.cpp wav_recording.h microphone.h third_party/miniaudio/miniaudio.h
	$(CXX) $(CXXFLAGS) -I. -Wall -g -Os $(RECORDER_FLAGS) -c $< -o $@

# Standalone offline inference tools share the host app's model objects.
MODEL_OBJECTS := $(filter EdgeImpulse-AI-Model/%,$(COBJECTS) $(CXXOBJECTS) $(CCOBJECTS))
REPLAY := $(BUILD_PATH)/replay_audio
AUDIO_TEST := $(BUILD_PATH)/test_audio_inference
MICROPHONE_TEST := $(BUILD_PATH)/test_microphone_stream
ifeq ($(OS), Windows_NT)
REPLAY := $(REPLAY).exe
AUDIO_TEST := $(AUDIO_TEST).exe
MICROPHONE_TEST := $(MICROPHONE_TEST).exe
endif

.PHONY: replay_audio test_audio_inference test_microphone_stream
replay_audio: $(REPLAY)

test_audio_inference: $(AUDIO_TEST)
	$(AUDIO_TEST)

test_microphone_stream: $(MICROPHONE_TEST)
	$(MICROPHONE_TEST)

audio_inference.o: audio_inference.cpp audio_inference.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $< -o $@

main.o: main.cpp audio_inference.h commands.h haptic_link.h host_keyboard.h microphone.h pcm_filter.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $< -o $@

host_keyboard.o: host_keyboard.cpp host_keyboard.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $< -o $@

tools/replay_audio.o: tools/replay_audio.cpp audio_inference.h third_party/miniaudio/miniaudio.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $< -o $@

microphone.o: microphone.cpp microphone.h third_party/miniaudio/miniaudio.h
	$(CXX) $(CXXFLAGS) -I. -Wall -g -Os $(RECORDER_FLAGS) -c $< -o $@

tests/test_audio_inference.o: tests/test_audio_inference.cpp audio_inference.cpp audio_inference.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -UNDEBUG -c $< -o $@

pcm_filter.o: pcm_filter.cpp pcm_filter.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) -c $< -o $@

# The test substitutes the device calls in microphone.cpp and exercises the real ring buffer.
tests/test_microphone_stream.o: tests/test_microphone_stream.cpp main.cpp microphone.cpp microphone.h wav_recording.h pcm_filter.h audio_inference.h host_keyboard.h commands.h haptic_link.h third_party/miniaudio/miniaudio.h
	$(CXX) $(CFLAGS) $(CXXFLAGS) $(RECORDER_FLAGS) -UNDEBUG -c $< -o $@

$(REPLAY): tools/replay_audio.o audio_inference.o microphone.o $(MODEL_OBJECTS)
ifeq ($(OS), Windows_NT)
	if not exist "$(BUILD_PATH)" mkdir "$(BUILD_PATH)"
	$(file >replay_link_objects.rsp,$^)
	$(CXX) @replay_link_objects.rsp -o $@ $(LDFLAGS) $(RECORDER_LIBS)
else
	mkdir -p "$(BUILD_PATH)"
	$(CXX) $^ -o $@ $(LDFLAGS) $(RECORDER_FLAGS) $(RECORDER_LIBS)
endif

$(AUDIO_TEST): tests/test_audio_inference.o $(MODEL_OBJECTS)
ifeq ($(OS), Windows_NT)
	if not exist "$(BUILD_PATH)" mkdir "$(BUILD_PATH)"
	$(file >audio_test_link_objects.rsp,$^)
	$(CXX) @audio_test_link_objects.rsp -o $@ $(LDFLAGS)
else
	mkdir -p "$(BUILD_PATH)"
	$(CXX) $^ -o $@ $(LDFLAGS)
endif

$(MICROPHONE_TEST): tests/test_microphone_stream.o wav_recording.o pcm_filter.o audio_inference.o host_keyboard.o commands.o haptic_link.o $(MODEL_OBJECTS)
ifeq ($(OS), Windows_NT)
	if not exist "$(BUILD_PATH)" mkdir "$(BUILD_PATH)"
	$(file >microphone_test_link_objects.rsp,$^)
	$(CXX) @microphone_test_link_objects.rsp -o $@ $(LDFLAGS) $(RECORDER_LIBS)
else
	mkdir -p "$(BUILD_PATH)"
	$(CXX) $^ -o $@ $(LDFLAGS) $(RECORDER_FLAGS) $(RECORDER_LIBS)
endif

# Run command unit tests
.PHONY: test_commands
test_commands:
	$(CXX) $(CFLAGS) $(CXXFLAGS) -UNDEBUG tests/test_commands.cpp commands.cpp -o $(BUILD_PATH)/test_commands.exe
	$(BUILD_PATH)/test_commands.exe

# Run haptic link unit tests
.PHONY: test_haptics
test_haptics:
	$(CXX) $(CFLAGS) $(CXXFLAGS) -UNDEBUG tests/test_haptics.cpp haptic_link.cpp -o $(BUILD_PATH)/test_haptics.exe
	$(BUILD_PATH)/test_haptics.exe

# Remove compiled object files
.PHONY: clean
clean:
ifeq ($(OS), Windows_NT)
	del /Q $(subst /,\,$(patsubst %.c,%.o,$(CSOURCES))) >nul 2>&1 || exit 0
	del /Q $(subst /,\,$(patsubst %.cpp,%.o,$(CXXSOURCES))) >nul 2>&1 || exit 0
	del /Q $(subst /,\,$(patsubst %.cc,%.o,$(CCSOURCES))) >nul 2>&1 || exit 0
	del /Q "$(subst /,\,$(RECORDER))" >nul 2>&1 || exit 0
	del /Q tools\replay_audio.o tests\test_audio_inference.o replay_link_objects.rsp audio_test_link_objects.rsp >nul 2>&1 || exit 0
	del /Q "$(subst /,\,$(REPLAY))" "$(subst /,\,$(AUDIO_TEST))" >nul 2>&1 || exit 0
	del /Q wav_recording.o tools\record_mic.o tests\test_microphone_stream.o microphone_test_link_objects.rsp "$(subst /,\,$(MICROPHONE_TEST))" >nul 2>&1 || exit 0
else
	rm -f $(COBJECTS)
	rm -f $(CCOBJECTS)
	rm -f $(CXXOBJECTS)
	rm -f "$(RECORDER)"
	rm -f tools/replay_audio.o tests/test_audio_inference.o "$(REPLAY)" "$(AUDIO_TEST)"
	rm -f wav_recording.o tools/record_mic.o tests/test_microphone_stream.o "$(MICROPHONE_TEST)"
endif
