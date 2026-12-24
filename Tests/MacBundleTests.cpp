// Exercise a specific bundle in a fresh process, even if an older version is installed.
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
constexpr int frames = 128;
constexpr float testValue = 0.0625f;

void check(bool result, const char* operation)
{
    if (!result)
    {
        std::fprintf(stderr, "Failed to %s\n", operation);
        std::exit(1);
    }
}

OSStatus supplyInput(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*,
                     UInt32, UInt32 count, AudioBufferList* data)
{
    for (UInt32 i = 0; i < data->mNumberBuffers; ++i)
        std::fill_n(static_cast<float*>(data->mBuffers[i].mData), count, testValue);
    return noErr;
}

void testAU(CFBundleRef bundle)
{
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(
        CFBundleGetFunctionPointerForName(bundle, CFSTR("Mode3AUFactory")));
    check(factory != nullptr, "find the AU factory");
    AudioComponentDescription desc{kAudioUnitType_Effect, 'Md03', 'WAsh', 0, 0};
    // Runtime registration is private to this process. Instantiate the returned
    // component directly, without looking up a matching installed component.
    auto component = AudioComponentRegister(&desc, CFSTR("Will Ashby: Mode3"), 0, factory);
    check(component != nullptr, "register the AU in this process");
    AudioComponentInstance instance{};
    check(AudioComponentInstanceNew(component, &instance) == noErr, "instantiate the AU");
    AURenderCallbackStruct input{supplyInput, nullptr};
    check(AudioUnitSetProperty(instance, kAudioUnitProperty_SetRenderCallback,
                               kAudioUnitScope_Input, 0, &input, sizeof input) == noErr, "attach AU input");
    check(AudioUnitInitialize(instance) == noErr, "initialize the AU");
    AudioTimeStamp time{};
    time.mFlags = kAudioTimeStampSampleTimeValid;
    AudioUnitRenderActionFlags flags{};
    float samples[2][frames]{};
    struct { UInt32 count; AudioBuffer buffers[2]; } output{
        2, {{1, sizeof samples[0], samples[0]}, {1, sizeof samples[1], samples[1]}}};
    check(AudioUnitRender(instance, &flags, &time, 0, frames,
                          reinterpret_cast<AudioBufferList*>(&output)) == noErr, "render the AU");
    for (auto& channel : samples)
        for (auto sample : channel)
            check(sample == testValue, "pass stereo input through the AU");
    check(AudioUnitUninitialize(instance) == noErr, "uninitialize the AU");
    check(AudioComponentInstanceDispose(instance) == noErr, "dispose of the AU");
}

void testVST3(CFBundleRef bundle)
{
    using namespace Steinberg;
    using namespace Steinberg::Vst;
    auto entry = reinterpret_cast<bool (*)(CFBundleRef)>(
        CFBundleGetFunctionPointerForName(bundle, CFSTR("bundleEntry")));
    auto exitModule = reinterpret_cast<bool (*)()>(
        CFBundleGetFunctionPointerForName(bundle, CFSTR("bundleExit")));
    auto getFactory = reinterpret_cast<IPluginFactory* (*)()>(
        CFBundleGetFunctionPointerForName(bundle, CFSTR("GetPluginFactory")));
    check(entry && exitModule && getFactory && entry(bundle), "open the VST3");
    auto* factory = getFactory();
    check(factory != nullptr, "get the VST3 factory");
    void* instance{};
    for (int i = 0; i < factory->countClasses(); ++i)
    {
        PClassInfo info{};
        check(factory->getClassInfo(i, &info) == kResultOk, "read VST3 class info");
        if (std::strcmp(info.category, kVstAudioEffectClass) == 0 && std::strcmp(info.name, "Mode3") == 0)
        {
            check(factory->createInstance(info.cid, IComponent_iid, &instance) == kResultOk, "create the VST3");
            break;
        }
    }
    auto* component = static_cast<IComponent*>(instance);
    check(component && component->initialize(nullptr) == kResultOk, "initialize the VST3");
    void* processor{};
    check(component->queryInterface(IAudioProcessor_iid, &processor) == kResultOk, "query the processor");
    auto* audio = static_cast<IAudioProcessor*>(processor);
    SpeakerArrangement leftRight = SpeakerArr::kStereo;
    check(audio->setBusArrangements(&leftRight, 1, &leftRight, 1) == kResultOk, "set VST3 stereo I/O");
    check(component->activateBus(kAudio, kInput, 0, true) == kResultOk, "activate VST3 input");
    check(component->activateBus(kAudio, kOutput, 0, true) == kResultOk, "activate VST3 output");
    ProcessSetup setup{kRealtime, kSample32, frames, 48000.0};
    check(audio->setupProcessing(setup) == kResultOk, "prepare VST3 processing");
    check(component->setActive(true) == kResultOk, "activate the VST3");
    audio->setProcessing(true);
    float in[2][frames]{}, out[2][frames]{};
    float* inputs[]{in[0], in[1]};
    float* outputs[]{out[0], out[1]};
    for (auto& channel : in)
        std::fill_n(channel, frames, testValue);
    AudioBusBuffers from, to;
    from.numChannels = to.numChannels = 2;
    from.channelBuffers32 = inputs;
    to.channelBuffers32 = outputs;
    ProcessData data;
    data.numSamples = frames;
    data.numInputs = data.numOutputs = 1;
    data.inputs = &from;
    data.outputs = &to;
    check(audio->process(data) == kResultOk, "process the VST3");
    for (auto& channel : out)
        for (auto sample : channel)
            check(sample == testValue, "pass stereo input through the VST3");
    audio->setProcessing(false);
    component->setActive(false);
    audio->release();
    component->terminate();
    component->release();
    factory->release();
    check(exitModule(), "close the VST3");
}
}

int main(int argc, char** argv)
{
    check(argc == 3, "provide AU or VST3 and the absolute bundle path");
    auto url = CFURLCreateFromFileSystemRepresentation(nullptr,
        reinterpret_cast<const UInt8*>(argv[2]), std::strlen(argv[2]), true);
    check(url != nullptr, "resolve bundle URL");
    auto bundle = CFBundleCreate(nullptr, url);
    CFRelease(url);
    check(bundle && CFBundleLoadExecutable(bundle), "load the specified executable");
    if (std::strcmp(argv[1], "AU") == 0)
        testAU(bundle);
    else
        testVST3(bundle);
    CFRelease(bundle);
    std::printf("%s stereo pass-through OK: %s\n", argv[1], argv[2]);
}
