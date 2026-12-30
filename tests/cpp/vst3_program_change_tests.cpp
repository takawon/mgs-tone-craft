// SPDX-License-Identifier: AGPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <pluginterfaces/base/ibstream.h>
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstevents.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
#include <pluginterfaces/vst/ivstunits.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace std::chrono_literals;

constexpr int32 blockSize = 256;
constexpr double sampleRate = 48000.0;
constexpr ParamID programId = 1886548852;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Releaser {
    void operator()(FUnknown* object) const { object->release(); }
};

template<class T>
using Handle = std::unique_ptr<T, Releaser>;

template<class T>
Handle<T> create(IPluginFactory& factory, const TUID& cid, const TUID& iid) {
    T* result = nullptr;
    require(factory.createInstance(cid, iid, reinterpret_cast<void**>(&result)) == kResultOk
                && result, "createInstance");
    return Handle<T>(result);
}

template<class T>
Handle<T> query(FUnknown& object, const TUID& iid) {
    T* result = nullptr;
    require(object.queryInterface(iid, reinterpret_cast<void**>(&result)) == kResultOk
                && result, "queryInterface");
    return Handle<T>(result);
}

template<class T>
class Borrowed : public T {
public:
    tresult PLUGIN_API queryInterface(const TUID, void** object) override {
        *object = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
};

// A single public SDK parameter queue. Record each point requested by JUCE.
class ProgramChanges final : public Borrowed<IParameterChanges> {
public:
    struct Point { int32 offset; ParamValue value; };
    explicit ProgramChanges(std::initializer_list<Point> points) : queue_(points) {}

    int32 PLUGIN_API getParameterCount() override { return 1; }
    IParamValueQueue* PLUGIN_API getParameterData(int32 index) override {
        return index == 0 ? &queue_ : nullptr;
    }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID&, int32&) override {
        return nullptr;
    }
    bool readOnly(int32 expected) const {
        return queue_.readCount == 1 && queue_.lastRead == expected;
    }

private:
    class Queue final : public Borrowed<IParamValueQueue> {
    public:
        explicit Queue(std::initializer_list<Point> points) : points_(points) {}
        ParamID PLUGIN_API getParameterId() override { return programId; }
        int32 PLUGIN_API getPointCount() override { return static_cast<int32>(points_.size()); }
        tresult PLUGIN_API getPoint(int32 index, int32& offset, ParamValue& value) override {
            ++readCount;
            lastRead = index;
            if (index < 0 || index >= getPointCount()) return kInvalidArgument;
            const auto& point = points_[static_cast<std::size_t>(index)];
            offset = point.offset;
            value = point.value;
            return kResultOk;
        }
        tresult PLUGIN_API addPoint(int32, ParamValue, int32&) override {
            return kNotImplemented;
        }
        int readCount{};
        int32 lastRead{-1};

    private:
        std::vector<Point> points_;
    };
    Queue queue_;
};

class NoteOn final : public Borrowed<IEventList> {
public:
    int32 PLUGIN_API getEventCount() override { return 1; }
    tresult PLUGIN_API getEvent(int32 index, Event& event) override {
        if (index != 0) return kInvalidArgument;
        event = {};
        event.sampleOffset = 96;
        event.type = Event::kNoteOnEvent;
        event.noteOn.pitch = 60;
        event.noteOn.velocity = 1.0f;
        event.noteOn.noteId = 1;
        return kResultOk;
    }
    tresult PLUGIN_API addEvent(Event&) override { return kNotImplemented; }
};

class StateWriter final : public Borrowed<IBStream> {
public:
    tresult PLUGIN_API write(void* buffer, int32 count, int32* written) override {
        const auto* data = static_cast<const unsigned char*>(buffer);
        bytes.insert(bytes.end(), data, data + count);
        if (written) *written = count;
        return kResultOk;
    }
    tresult PLUGIN_API read(void*, int32, int32*) override { return kNotImplemented; }
    tresult PLUGIN_API seek(int64, int32, int64*) override { return kNotImplemented; }
    tresult PLUGIN_API tell(int64*) override { return kNotImplemented; }

    std::vector<unsigned char> bytes;
};

int savedProgram(IComponent& component) {
    StateWriter state;
    require(component.getState(&state) == kResultOk, "getState");
    // State v3 prefix: eight magic bytes, version, size, flags, master, then
    // playing and editing bytes. JUCE appends its own data after the MGSTC State.
    require(state.bytes.size() >= 26 && std::memcmp(state.bytes.data(), "MGSTCPS1", 8) == 0
                && state.bytes[8] == 3, "expected MGSTC State v3");
    require(state.bytes[25] == 0, "Program Change altered the editing address");
    return state.bytes[24];
}

class Playback {
public:
    explicit Playback(IAudioProcessor& processor) : processor_(processor) {}

    float blocks(int count, IParameterChanges* changes = nullptr, IEventList* notes = nullptr) {
        // Keep product rendering and State/Controller calls on distinct threads.
        return std::async(std::launch::async, [this, count, changes, notes] {
            float peak = 0.0f;
            for (int i = 0; i < count; ++i) {
                peak = std::max(peak, block(i == 0 ? changes : nullptr, i == 0 ? notes : nullptr));
            }
            return peak;
        }).get();
    }

    void waitForProgram(IComponent& component, int expected, const char* failure) {
        // The control thread prepares requests asynchronously. This timeout is
        // a test bound, independent of the production latency requirement.
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        do {
            blocks(4);
            if (savedProgram(component) == expected) return;
            std::this_thread::sleep_for(5ms);
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error(failure);
    }

private:
    float block(IParameterChanges* changes, IEventList* notes) {
        std::array<float, blockSize> left{}, right{};
        std::array<float*, 2> channels{left.data(), right.data()};
        AudioBusBuffers output{};
        output.numChannels = static_cast<int32>(channels.size());
        output.channelBuffers32 = channels.data();

        ProcessContext context{};
        context.state = ProcessContext::kPlaying;
        context.sampleRate = sampleRate;
        context.projectTimeSamples = nextSample_;
        nextSample_ += blockSize;

        ProcessData data{};
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = blockSize;
        data.numOutputs = 1;
        data.outputs = &output;
        data.inputParameterChanges = changes;
        data.inputEvents = notes;
        data.processContext = &context;
        require(processor_.process(data) == kResultOk, "process");

        float peak = 0;
        for (const auto* channel : channels) {
            for (int i = 0; i < blockSize; ++i) {
                require(std::isfinite(channel[i]), "nonfinite product PCM");
                peak = std::max(peak, std::abs(channel[i]));
            }
        }
        return peak;
    }

    IAudioProcessor& processor_;
    int64 nextSample_{};
};

void checkProgramMetadata(IEditController& controller) {
    auto units = query<IUnitInfo>(controller, INLINE_UID_OF(IUnitInfo));
    UnitInfo root{};
    ProgramListInfo list{};
    require(units->getUnitInfo(0, root) == kResultOk && root.id == kRootUnitId, "root unit");
    require(units->getProgramListCount() == 1
                && units->getProgramListInfo(0, list) == kResultOk
                && list.programCount == 128 && list.id == programId
                && root.programListId == list.id, "native Program List metadata");
    for (int32 index = 0; index < list.programCount; ++index) {
        String128 name{};
        require(units->getProgramName(list.id, index, name) == kResultOk, "Program name lookup");
        const int display = index + 1;
        require(name[0] == 'P' && name[1] == '0' + display / 100
                    && name[2] == '0' + display / 10 % 10 && name[3] == '0' + display % 10,
                "fixed P001–P128 Program name prefixes");
    }
    int count = 0;
    for (int32 i = 0; i < controller.getParameterCount(); ++i) {
        ParameterInfo info{};
        require(controller.getParameterInfo(i, info) == kResultOk, "parameter metadata");
        if ((info.flags & ParameterInfo::kIsProgramChange) == 0) continue;
        require(info.id == programId && info.stepCount == 127
                    && (info.flags & ParameterInfo::kCanAutomate) != 0, "native Program parameter");
        ++count;
    }
    require(count == 1, "one Program Change parameter expected");
    std::cout << "Program List 128, P001–P128, ParamID " << programId
              << ", kIsProgramChange and kCanAutomate\n";
}

void checkPlayback(IComponent& component, IEditController& controller, IAudioProcessor& processor) {
    Playback playback(processor);
    NoteOn note;
    constexpr float silence = 1.0e-6f;
    require(savedProgram(component) == 0, "initial Program 0");
    const float initialPeak = playback.blocks(16, nullptr, &note);
    require(initialPeak > silence, "P001 should produce PCM before any Program Change");

    ProgramChanges folded{{32, 0}, {96, 1.0 / 127.0}, {192, 0}};
    playback.blocks(16, &folded);
    require(folded.readOnly(2) && savedProgram(component) == 0, "0 -> 1 -> 0 must read only point 2");

    ProgramChanges pc1{{96, 1.0 / 127.0}};
    playback.blocks(1, &pc1);
    require(pc1.readOnly(0), "single Program 1 point");
    playback.waitForProgram(component, 1, "queue Program 1 never committed");
    playback.blocks(16);
    const float p002Peak = playback.blocks(16, nullptr, &note);
    require(p002Peak <= silence, "P002 is empty and must produce silence");

    ProgramChanges pc0{{96, 0}};
    playback.blocks(1, &pc0);
    require(pc0.readOnly(0), "single Program 0 point");
    playback.waitForProgram(component, 0, "queue Program 0 never committed");
    playback.blocks(16);
    const float resumedPeak = playback.blocks(16, nullptr, &note);
    require(resumedPeak > silence, "queue Program 0 must restore P001 PCM");

    ProgramChanges upper{{32, 0}, {192, 1.0}};
    playback.blocks(1, &upper);
    require(upper.readOnly(1), "0 -> 127 must read only point 1");
    playback.waitForProgram(component, 127, "queue Program 127 never committed");
    playback.blocks(16);
    const float p128Peak = playback.blocks(16, nullptr, &note);
    require(p128Peak <= silence, "P128 is empty and must produce silence");

    require(controller.setParamNormalized(programId, 0.0) == kResultOk, "Controller Program 0");
    playback.waitForProgram(component, 0, "Controller Program 0 never committed");
    playback.blocks(16);
    require(playback.blocks(16, nullptr, &note) > silence, "Controller Program 0 restores PCM");
    // Observe rapid Controller re-selection separately from playback queues.
    controller.setParamNormalized(programId, 1.0 / 127.0);
    controller.setParamNormalized(programId, 0.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    playback.blocks(4);
    require(savedProgram(component) == 0, "Controller re-selection must cancel the pending switch");
    std::cout << "Controller 0 -> 1 -> 0 observed State index=" << static_cast<int>(savedProgram(component)) << '\n';
    std::cout << "48 kHz / 256 samples, editor closed. Peaks P001 " << initialPeak
              << ", P002 " << p002Peak << ", P001 " << resumedPeak << ", P128 " << p128Peak
              << ". Queue 0 -> 1 -> 0 and 0 -> 127 used their final point. Controller returned to P001.\n";
}

void exercise(IPluginFactory& factory) {
    TUID componentId{};
    bool found = false;
    for (int32 i = 0; i < factory.countClasses(); ++i) {
        PClassInfo info{};
        if (factory.getClassInfo(i, &info) == kResultOk
                && std::strcmp(info.category, kVstAudioEffectClass) == 0) {
            std::memcpy(componentId, info.cid, sizeof componentId);
            found = true;
            break;
        }
    }
    require(found, "audio component class missing");
    auto component = create<IComponent>(factory, componentId, INLINE_UID_OF(IComponent));
    require(component->initialize(nullptr) == kResultOk, "component initialize");
    TUID controllerId{};
    require(component->getControllerClassId(controllerId) == kResultOk, "controller class");
    auto controller = create<IEditController>(factory, controllerId, INLINE_UID_OF(IEditController));
    require(controller->initialize(nullptr) == kResultOk, "controller initialize");

    auto componentLink = query<IConnectionPoint>(*component, INLINE_UID_OF(IConnectionPoint));
    auto controllerLink = query<IConnectionPoint>(*controller, INLINE_UID_OF(IConnectionPoint));
    require(componentLink->connect(controllerLink.get()) == kResultOk, "component connect");
    require(controllerLink->connect(componentLink.get()) == kResultOk, "controller connect");

    auto processor = query<IAudioProcessor>(*component, INLINE_UID_OF(IAudioProcessor));
    ProcessSetup setup{};
    setup.processMode = kRealtime;
    setup.symbolicSampleSize = kSample32;
    setup.maxSamplesPerBlock = blockSize;
    setup.sampleRate = sampleRate;
    require(processor->setupProcessing(setup) == kResultOk, "setup");
    require(component->activateBus(kAudio, kOutput, 0, true) == kResultOk, "audio output");
    require(component->activateBus(kEvent, kInput, 0, true) == kResultOk, "MIDI input");
    require(component->setActive(true) == kResultOk, "activate");
    require(processor->setProcessing(true) == kResultOk, "start");

    const auto shutdown = [&] {
        processor->setProcessing(false);
        component->setActive(false);
        controllerLink->disconnect(componentLink.get());
        componentLink->disconnect(controllerLink.get());
        controller->terminate();
        component->terminate();
    };
    try {
        checkProgramMetadata(*controller);
        checkPlayback(*component, *controller, *processor);
    } catch (...) {
        shutdown();
        throw;
    }
    shutdown();
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "usage: mgstc_vst3_program_change_tests <product VST3 module>");
        HMODULE library = LoadLibraryW(argv[1]);
        require(library != nullptr, "LoadLibraryW");
        const auto init = reinterpret_cast<bool(*)()>(GetProcAddress(library, "InitDll"));
        const auto exit = reinterpret_cast<bool(*)()>(GetProcAddress(library, "ExitDll"));
        const auto getFactory = reinterpret_cast<IPluginFactory*(PLUGIN_API*)()>(
            GetProcAddress(library, "GetPluginFactory"));
        require(init && exit && getFactory && init(), "module exports or initialization");
        {
            Handle<IPluginFactory> factory(getFactory());
            require(factory != nullptr, "factory");
            exercise(*factory);
        }
        exit();
        FreeLibrary(library);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "VST3 Program Change: " << error.what() << '\n';
        return 1;
    }
}
