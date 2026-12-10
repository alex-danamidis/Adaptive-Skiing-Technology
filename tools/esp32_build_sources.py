from pathlib import Path

Import('env')

project = Path(env.subst('$PROJECT_DIR'))
repo = next(path for path in project.parents if (path / 'EdgeImpulse-AI-Model').is_dir())
src = repo / 'src'
model = repo / 'EdgeImpulse-AI-Model'
env.Append(CPPPATH=[str(src), str(model)])

if env.GetProjectOption('custom_esp_acceleration', 'no') == 'yes':
    espressif = model / 'edge-impulse-sdk' / 'porting' / 'espressif'
    nn = espressif / 'ESP-NN'
    dsp = espressif / 'esp-dsp' / 'modules'
    env.Append(CPPPATH=[str(nn / 'include'), str(nn / 'src' / 'common'),
                        str(dsp / 'common' / 'include'), str(dsp / 'fft' / 'include')])
    # ESP-NN assembly needs the ESP-IDF target macro while preprocessing.
    env.Append(ASPPFLAGS=['-include', 'sdkconfig.h'])
    env.BuildSources('$BUILD_DIR/esp_nn', str(nn), [
        '+<src/*/*_ansi.c>',
        '+<src/*/*_opt.c>',
        '+<src/*/*esp32s3.c>',
        '+<src/*/*esp32s3.S>',
    ])
    env.BuildSources('$BUILD_DIR/esp_dsp', str(dsp), [
        '+<common/misc/dsps_pwroftwo.cpp>',
        '+<fft/float/dsps_fft2r_fc32_ansi.c>',
        '+<fft/float/dsps_fft2r_bitrev_tables_fc32.c>',
        '+<fft/float/dsps_fft2r_fc32_aes3_.S>',
        '+<fft/float/dsps_bit_rev_lookup_fc32_aes3.S>',
    ])

env.BuildSources('$BUILD_DIR/ast_host', str(src), [
    '+<audio_filter.cpp>',
    '+<voice_recognition.cpp>',
    '+<commands.cpp>',
])
env.BuildSources('$BUILD_DIR/ast_model', str(model), [
    '+<tflite-model/*.cpp>',
    '+<edge-impulse-sdk/dsp/kissfft/*.cpp>',
    '+<edge-impulse-sdk/dsp/dct/*.cpp>',
    '+<edge-impulse-sdk/dsp/memory.cpp>',
    '+<edge-impulse-sdk/porting/espressif/ei_classifier_porting.cpp>',
    '+<edge-impulse-sdk/porting/espressif/debug_log.cpp>',
    '+<edge-impulse-sdk/tensorflow/lite/c/common.c>',
    '+<edge-impulse-sdk/tensorflow/lite/core/api/*.cc>',
    '+<edge-impulse-sdk/tensorflow/lite/kernels/*.cc>',
    '+<edge-impulse-sdk/tensorflow/lite/kernels/internal/*.cc>',
    '+<edge-impulse-sdk/tensorflow/lite/micro/*.cc>',
    '+<edge-impulse-sdk/tensorflow/lite/micro/kernels/*.cc>',
    '+<edge-impulse-sdk/tensorflow/lite/micro/memory_planner/*.cc>',
])
