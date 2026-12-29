/*
  Clarus - sound on Linux: microphones, outputs and the virtual mic.

  Uses the PulseAudio client library, which works the same on PipeWire (what
  current distributions run, through pipewire-pulse) and on PulseAudio itself.
  JUCE's own Linux backends are left out: ALSA lists dozens of raw device names
  and can't reach the virtual mic, and JACK is rarely running.

  The virtual mic needs no driver. Clarus asks the sound server for two devices:
    "Clarus Send"   an output that plays nowhere; Clarus sends the voice to it
    "Clarus Mic"    a mic that carries what "Clarus Send" gets; games pick this
  They stay until the sound server restarts (sign-out), like an installed driver
  would, so a program that uses the mic does not lose it when Clarus closes.

  Thread use: the server's events arrive on PulseAudio's own thread. Each open
  device has one or two audio threads of its own. Everything else runs on the
  message thread. PulseServer::Lock guards every libpulse call.
*/

#pragma once

#if JUCE_LINUX

#include "DefaultMic.h"
#include "Monitor.h"

#include <pulse/pulseaudio.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace clarus
{

//==============================================================================
/** The connection to the sound server, shared by everything in the engine. */
class PulseServer
{
public:
    static constexpr const char* sendId   = "clarus_send";
    static constexpr const char* micId    = "clarus_mic";
    static constexpr const char* sendName = "Clarus Send";
    static constexpr const char* micName  = "Clarus Mic";

    struct Device { juce::String id, name; bool isMonitor = false; };

    static PulseServer& get()
    {
        static PulseServer instance;
        return instance;
    }

    struct Lock
    {
        explicit Lock (PulseServer& s) : loop (s.loop) { pa_threaded_mainloop_lock (loop); }
        ~Lock() { pa_threaded_mainloop_unlock (loop); }
        pa_threaded_mainloop* loop;
        JUCE_DECLARE_NON_COPYABLE (Lock)
    };

    /** Connects, or connects again after the sound server restarted. */
    bool connect()
    {
        const Lock l (*this);
        return connectLocked();
    }

    /** The microphones (inputs) or outputs, as the desktop's sound settings name them. */
    juce::Array<Device> devices (bool inputs)
    {
        const Lock l (*this);
        Listing listing { loop, {} };
        if (! connectLocked()) return {};

        if (inputs)
            wait (pa_context_get_source_info_list (context, [] (pa_context*, const pa_source_info* i, int end, void* p)
            {
                auto& to = *static_cast<Listing*> (p);
                if (end == 0 && i != nullptr)
                    to.found.add ({ juce::String::fromUTF8 (i->name), nameOf (i->description, i->name), i->monitor_of_sink != PA_INVALID_INDEX });
                if (end != 0) pa_threaded_mainloop_signal (to.loop, 0);
            }, &listing));
        else
            wait (pa_context_get_sink_info_list (context, [] (pa_context*, const pa_sink_info* i, int end, void* p)
            {
                auto& to = *static_cast<Listing*> (p);
                if (end == 0 && i != nullptr)
                    to.found.add ({ juce::String::fromUTF8 (i->name), nameOf (i->description, i->name), false });
                if (end != 0) pa_threaded_mainloop_signal (to.loop, 0);
            }, &listing));

        return listing.found;
    }

    /** The id of the default mic or output, empty if there is none. */
    juce::String defaultDevice (bool input)
    {
        const Lock l (*this);
        struct Answer { pa_threaded_mainloop* loop; juce::String source, sink; } answer { loop, {}, {} };
        if (! connectLocked()) return {};

        wait (pa_context_get_server_info (context, [] (pa_context*, const pa_server_info* i, void* p)
        {
            auto& to = *static_cast<Answer*> (p);
            if (i != nullptr)
            {
                to.source = juce::String::fromUTF8 (i->default_source_name != nullptr ? i->default_source_name : "");
                to.sink   = juce::String::fromUTF8 (i->default_sink_name   != nullptr ? i->default_sink_name   : "");
            }
            pa_threaded_mainloop_signal (to.loop, 0);
        }, &answer));

        return input ? answer.source : answer.sink;
    }

    bool setDefaultDevice (bool input, const juce::String& id)
    {
        const Lock l (*this);
        Result result { loop, false };
        if (! connectLocked()) return false;
        const auto name = id.toStdString();
        wait (input ? pa_context_set_default_source (context, name.c_str(), onResult, &result)
                    : pa_context_set_default_sink   (context, name.c_str(), onResult, &result));
        return result.ok;
    }

    /** Makes the virtual mic if it isn't there yet. False if the server refused. */
    bool makeVirtualMic()
    {
        const auto has = [this] (bool input, const char* id)
        {
            for (auto& d : devices (input)) if (d.id == id) return true;
            return false;
        };

        const bool haveSend = has (false, sendId), haveMic = has (true, micId);
        if (haveSend && haveMic) return true;

        const auto oldSink = defaultDevice (false), oldSource = defaultDevice (true);

        // The low priority keeps PipeWire from making it the default output by itself: then
        // everything the user plays would go into the mic
        if (! haveSend && ! loadModule ("module-null-sink",
                                        "sink_name=" + juce::String (sendId) + " rate=48000 channels=2 channel_map=front-left,front-right "
                                        "sink_properties=\"device.description='" + sendName + "' device.icon_name='audio-input-microphone' priority.session=-100\""))
            return false;

        if (! haveMic && ! loadModule ("module-remap-source",
                                       "master=" + juce::String (sendId) + ".monitor source_name=" + micId + " channels=2 "
                                       "channel_map=front-left,front-right master_channel_map=front-left,front-right remix=no "
                                       "source_properties=\"device.description='" + micName + "' device.icon_name='audio-input-microphone'\""))
            return false;

        // Some setups switch to every new device: sound must not start playing into the mic
        if (oldSink.isNotEmpty() && oldSink != sendId && defaultDevice (false) == sendId) setDefaultDevice (false, oldSink);
        if (oldSource.isNotEmpty() && oldSource != micId && defaultDevice (true) == micId) setDefaultDevice (true, oldSource);
        return has (false, sendId) && has (true, micId);
    }

    /** Called on PulseAudio's thread when a device comes or goes. */
    std::function<void()> onDevicesChanged;

    pa_threaded_mainloop* loop = nullptr;
    pa_context* context = nullptr;   // only with the Lock held

private:
    struct Listing { pa_threaded_mainloop* loop; juce::Array<Device> found; };
    struct Result  { pa_threaded_mainloop* loop; bool ok; };

    PulseServer()
    {
        loop = pa_threaded_mainloop_new();
        pa_threaded_mainloop_start (loop);
    }

    ~PulseServer()
    {
        {
            const Lock l (*this);
            onDevicesChanged = nullptr;
            dropContext();
        }
        pa_threaded_mainloop_stop (loop);
        pa_threaded_mainloop_free (loop);
    }

    bool ready = false;

    static juce::String nameOf (const char* description, const char* id)
    {
        const auto text = juce::String::fromUTF8 (description != nullptr ? description : "").trim();
        return text.isNotEmpty() ? text : juce::String::fromUTF8 (id);
    }

    static void onResult (pa_context*, int success, void* p)
    {
        auto& r = *static_cast<Result*> (p);
        r.ok = success != 0;
        pa_threaded_mainloop_signal (r.loop, 0);
    }

    void dropContext()
    {
        if (context == nullptr) return;
        pa_context_set_state_callback (context, nullptr, nullptr);
        pa_context_set_subscribe_callback (context, nullptr, nullptr);
        pa_context_disconnect (context);
        pa_context_unref (context);
        context = nullptr;
    }

    bool connectLocked()
    {
        if (context != nullptr && pa_context_get_state (context) == PA_CONTEXT_READY) return true;
        dropContext();

        context = pa_context_new (pa_threaded_mainloop_get_api (loop), "Clarus");
        if (context == nullptr) return false;
        pa_context_set_state_callback (context, [] (pa_context* c, void* p)
        {
            auto& me = *static_cast<PulseServer*> (p);
            pa_threaded_mainloop_signal (me.loop, 0);
            if (me.ready && ! PA_CONTEXT_IS_GOOD (pa_context_get_state (c)))   // the server restarted
            {
                me.ready = false;
                if (me.onDevicesChanged) me.onDevicesChanged();
            }
        }, this);

        if (pa_context_connect (context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) { dropContext(); return false; }

        for (;;)
        {
            const auto state = pa_context_get_state (context);
            if (state == PA_CONTEXT_READY) break;
            if (! PA_CONTEXT_IS_GOOD (state)) { dropContext(); return false; }
            pa_threaded_mainloop_wait (loop);
        }

        pa_context_set_subscribe_callback (context, [] (pa_context*, pa_subscription_event_type_t t, uint32_t, void* p)
        {
            const auto type = t & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
            auto& me = *static_cast<PulseServer*> (p);
            if ((type == PA_SUBSCRIPTION_EVENT_NEW || type == PA_SUBSCRIPTION_EVENT_REMOVE) && me.onDevicesChanged)
                me.onDevicesChanged();
        }, this);
        if (auto* op = pa_context_subscribe (context, (pa_subscription_mask_t) (PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE), nullptr, nullptr))
            pa_operation_unref (op);
        ready = true;
        return true;
    }

    /** Waits for an answer. Ends too when the server goes away meanwhile. */
    void wait (pa_operation* op)
    {
        if (op == nullptr) return;
        while (pa_operation_get_state (op) == PA_OPERATION_RUNNING && PA_CONTEXT_IS_GOOD (pa_context_get_state (context)))
            pa_threaded_mainloop_wait (loop);
        if (pa_operation_get_state (op) == PA_OPERATION_RUNNING) pa_operation_cancel (op);
        pa_operation_unref (op);
    }

    bool loadModule (const char* name, const juce::String& arguments)
    {
        const Lock l (*this);
        Result result { loop, false };
        if (! connectLocked()) return false;
        wait (pa_context_load_module (context, name, arguments.toRawUTF8(), [] (pa_context*, uint32_t index, void* p)
        {
            auto& r = *static_cast<Result*> (p);
            r.ok = index != PA_INVALID_INDEX;
            pa_threaded_mainloop_signal (r.loop, 0);
        }, &result));
        return result.ok;
    }

    JUCE_DECLARE_NON_COPYABLE (PulseServer)
};

//==============================================================================
/** One mic, one output, or a mic and an output together.

    The mic sets the pace: each block it delivers goes through the callback. The
    output has its own thread and its own clock, so the sound passes through a
    Monitor, which evens out the difference between the two clocks (Monitor.h).
    With an output alone, the output sets the pace. */
class PulseDevice final : public juce::AudioIODevice
{
public:
    PulseDevice (const juce::String& nameToShow, const juce::String& inputId, const juce::String& outputId)
        : AudioIODevice (nameToShow, "PulseAudio"), in (*this, true), out (*this, false)
    {
        in.id = inputId;
        out.id = outputId;
    }

    ~PulseDevice() override { close(); }

    juce::StringArray getInputChannelNames() override  { return channelNames (in); }
    juce::StringArray getOutputChannelNames() override { return channelNames (out); }
    // The sound server converts to the device's own rate, so 48 kHz always works
    juce::Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0, 96000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override    { return { 128, 240, 256, 480, 512, 960, 1024, 2048 }; }
    int getDefaultBufferSize() override { return 480; }   // 10 ms at 48 kHz

    juce::String open (const juce::BigInteger& inputs, const juce::BigInteger& outputs, double sampleRate, int bufferSize) override
    {
        close();
        error = {};
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        block = bufferSize > 0 ? bufferSize : getDefaultBufferSize();
        inputBits = outputBits = 0;
        if (in.id.isNotEmpty())  inputBits.setRange (0, 2, ! inputs.isZero());
        if (out.id.isNotEmpty()) outputBits.setRange (0, 2, ! outputs.isZero());

        if (! PulseServer::get().connect())
            return error = "the sound server (PipeWire or PulseAudio) isn't running";
        if (! inputBits.isZero())  error = in.connect();
        if (error.isEmpty() && ! outputBits.isZero()) error = out.connect();
        if (error.isEmpty() && inputBits.isZero() && outputBits.isZero()) error = "no device was chosen";
        if (error.isNotEmpty()) { const auto e = error; close(); return error = e; }
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        in.disconnect();
        out.disconnect();
        opened = false;
    }

    void start (juce::AudioIODeviceCallback* toCall) override
    {
        if (! opened || toCall == nullptr || callback.load() != nullptr) return;
        toCall->audioDeviceAboutToStart (this);
        callback = toCall;
        failed = false;
        if (in.stream != nullptr && out.stream != nullptr) bridge.prepare (rate, block, block);
        for (auto* s : { &in, &out }) s->begin();
    }

    void stop() override
    {
        if (callback.load() == nullptr) return;
        for (auto* s : { &in, &out }) s->end();
        auto* old = callback.load();
        callback = nullptr;
        old->audioDeviceStopped();
    }

    bool isOpen() override    { return opened; }
    bool isPlaying() override { return callback.load() != nullptr && ! failed.load(); }
    juce::String getLastError() override { return error; }

    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override     { return rate; }
    int getCurrentBitDepth() override          { return 32; }
    juce::BigInteger getActiveInputChannels() const override  { return inputBits; }
    juce::BigInteger getActiveOutputChannels() const override { return outputBits; }
    int getInputLatencyInSamples() override  { return inputBits.isZero() ? 0 : block; }
    int getOutputLatencyInSamples() override { return outputBits.isZero() ? 0 : Side::queuedBlocks * block + (in.stream != nullptr ? bridge.getTargetFill() : 0); }
    int getXRunCount() const noexcept override { return xruns.load(); }

private:
    //==========================================================================
    /** The recording or the playing half, with its own stream and thread. */
    struct Side final : juce::Thread
    {
        static constexpr int queuedBlocks = 2;   // how much sound waits at the server

        Side (PulseDevice& o, bool isInput) : Thread (isInput ? "Clarus mic" : "Clarus output"), owner (o), input (isInput) {}
        ~Side() override { end(); disconnect(); }

        juce::String connect()
        {
            auto& server = PulseServer::get();
            const PulseServer::Lock l (server);
            if (server.context == nullptr) return "the sound server stopped";

            const pa_sample_spec spec { PA_SAMPLE_FLOAT32NE, (uint32_t) owner.rate, 2 };
            const auto blockBytes = (uint32_t) ((size_t) owner.block * frameBytes);
            stream = pa_stream_new (server.context, input ? "Microphone" : "Voice", &spec, nullptr);
            if (stream == nullptr) return pa_strerror (pa_context_errno (server.context));

            pa_stream_set_state_callback (stream, [] (pa_stream*, void* p) { pa_threaded_mainloop_signal (static_cast<pa_threaded_mainloop*> (p), 0); }, server.loop);
            const auto wake = [] (pa_stream*, size_t, void* p) { pa_threaded_mainloop_signal (static_cast<pa_threaded_mainloop*> (p), 0); };
            pa_stream_set_read_callback (stream, wake, server.loop);
            pa_stream_set_write_callback (stream, wake, server.loop);

            pa_buffer_attr a;
            a.maxlength = input ? (uint32_t) -1 : blockBytes * (queuedBlocks + 2);
            a.tlength   = blockBytes * queuedBlocks;
            a.prebuf    = blockBytes;
            a.minreq    = blockBytes;
            a.fragsize  = blockBytes;

            // DONT_MOVE: a mic that is unplugged ends here and is reported. Without it the
            // server would carry on with some other mic without anybody being told.
            const auto flags = (pa_stream_flags_t) (PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE | PA_STREAM_START_CORKED);
            const auto name = id.toStdString();
            const int r = input ? pa_stream_connect_record (stream, name.c_str(), &a, flags)
                                : pa_stream_connect_playback (stream, name.c_str(), &a, flags, nullptr, nullptr);
            while (r >= 0)
            {
                const auto state = pa_stream_get_state (stream);
                if (state == PA_STREAM_READY) return {};
                if (! PA_STREAM_IS_GOOD (state)) break;
                pa_threaded_mainloop_wait (server.loop);
            }
            return pa_strerror (pa_context_errno (server.context));
        }

        void disconnect()
        {
            if (stream == nullptr) return;
            const PulseServer::Lock l (PulseServer::get());
            pa_stream_set_state_callback (stream, nullptr, nullptr);
            pa_stream_set_read_callback (stream, nullptr, nullptr);
            pa_stream_set_write_callback (stream, nullptr, nullptr);
            pa_stream_disconnect (stream);
            pa_stream_unref (stream);
            stream = nullptr;
            held = nullptr;
        }

        void begin()
        {
            if (stream == nullptr) return;
            left.assign ((size_t) owner.block, 0.0f);
            right.assign ((size_t) owner.block, 0.0f);
            outLeft = outRight = left;
            interleaved.assign ((size_t) owner.block * 2, 0.0f);
            filled = 0;
            cork (false);
            if (! startRealtimeThread (RealtimeOptions{}.withPriority (8)))   // needs rtprio rights, which not every desktop gives
                startThread (Priority::highest);
        }

        void end()
        {
            if (! isThreadRunning()) return;
            signalThreadShouldExit();
            {
                const PulseServer::Lock l (PulseServer::get());
                pa_threaded_mainloop_signal (PulseServer::get().loop, 0);
            }
            stopThread (4000);
            cork (true);
        }

        void cork (bool on)
        {
            const PulseServer::Lock l (PulseServer::get());
            if (stream != nullptr && pa_stream_get_state (stream) == PA_STREAM_READY)
                if (auto* op = pa_stream_cork (stream, on ? 1 : 0, nullptr, nullptr)) pa_operation_unref (op);
        }

        void run() override
        {
            while (! threadShouldExit())
                if (! (input ? recordBlock() : playBlock()))
                {
                    if (! threadShouldExit()) owner.reportFailure (input);
                    return;
                }
        }

        /** Waits until the stream has room or sound. False when it ended or the thread should stop. */
        template <typename Size>
        bool waitFor (Size&& size, size_t wanted)
        {
            for (;;)
            {
                if (threadShouldExit() || pa_stream_get_state (stream) != PA_STREAM_READY) return false;
                const size_t n = size (stream);
                if (n == (size_t) -1) return false;
                if (n >= wanted) return true;
                pa_threaded_mainloop_wait (PulseServer::get().loop);
            }
        }

        bool recordBlock()
        {
            {
                const PulseServer::Lock l (PulseServer::get());
                while (filled < interleaved.size())
                {
                    if (held == nullptr)
                    {
                        if (! waitFor (pa_stream_readable_size, 1)) return false;
                        const void* data = nullptr;
                        if (pa_stream_peek (stream, &data, &heldBytes) < 0) return false;
                        if (heldBytes == 0) continue;
                        if (data == nullptr) { pa_stream_drop (stream); ++owner.xruns; continue; }   // a gap
                        held = static_cast<const float*> (data);
                        heldPos = 0;
                    }
                    const size_t n = juce::jmin (interleaved.size() - filled, heldBytes / sizeof (float) - heldPos);
                    std::copy (held + heldPos, held + heldPos + n, interleaved.begin() + (std::ptrdiff_t) filled);
                    filled += n;
                    heldPos += n;
                    if (heldPos >= heldBytes / sizeof (float)) { pa_stream_drop (stream); held = nullptr; }
                }
                filled = 0;
            }

            for (size_t i = 0; i < left.size(); ++i) { left[i] = interleaved[2 * i]; right[i] = interleaved[2 * i + 1]; }
            const bool plays = owner.out.stream != nullptr;
            call (true, plays);
            if (plays) owner.bridge.push (outLeft.data(), outRight.data(), owner.block);
            return true;
        }

        bool playBlock()
        {
            const size_t bytes = interleaved.size() * sizeof (float);
            {
                const PulseServer::Lock l (PulseServer::get());
                if (! waitFor (pa_stream_writable_size, bytes)) return false;
            }

            if (owner.in.stream == nullptr)
                call (false, true);
            else
            {
                float* channels[] = { outLeft.data(), outRight.data() };
                owner.bridge.render (channels, 2, owner.block);
            }

            for (size_t i = 0; i < outLeft.size(); ++i) { interleaved[2 * i] = outLeft[i]; interleaved[2 * i + 1] = outRight[i]; }
            const PulseServer::Lock l (PulseServer::get());
            return pa_stream_get_state (stream) == PA_STREAM_READY
                && pa_stream_write (stream, interleaved.data(), bytes, nullptr, 0, PA_SEEK_RELATIVE) >= 0;
        }

        void call (bool hasInput, bool hasOutput)
        {
            const float* ins[] = { left.data(), right.data() };
            float* outs[] = { outLeft.data(), outRight.data() };
            std::fill (outLeft.begin(), outLeft.end(), 0.0f);
            std::fill (outRight.begin(), outRight.end(), 0.0f);
            owner.callback.load()->audioDeviceIOCallbackWithContext (hasInput ? ins : nullptr, hasInput ? 2 : 0,
                                                                    hasOutput ? outs : nullptr, hasOutput ? 2 : 0, owner.block, {});
        }

        static constexpr size_t frameBytes = 2 * sizeof (float);
        PulseDevice& owner;
        const bool input;
        juce::String id;
        pa_stream* stream = nullptr;
        std::vector<float> interleaved, left, right, outLeft, outRight;
        size_t filled = 0, heldBytes = 0, heldPos = 0;
        const float* held = nullptr;   // the server's own buffer, until pa_stream_drop
    };

    void reportFailure (bool input)
    {
        if (failed.exchange (true)) return;
        if (auto* c = callback.load())
            c->audioDeviceError (input ? "the microphone was unplugged or the sound server stopped"
                                       : "the output was unplugged or the sound server stopped");
    }

    static juce::StringArray channelNames (const Side& s) { return s.id.isNotEmpty() ? juce::StringArray { "Left", "Right" } : juce::StringArray(); }

    Side in, out;
    Monitor bridge;
    juce::BigInteger inputBits, outputBits;
    juce::String error;
    double rate = 48000.0;
    int block = 480;
    bool opened = false;
    std::atomic<bool> failed { false };
    std::atomic<int> xruns { 0 };
    std::atomic<juce::AudioIODeviceCallback*> callback { nullptr };
};

//==============================================================================
class PulseDeviceType final : public juce::AudioIODeviceType,
                              private juce::AsyncUpdater,
                              private juce::Timer
{
public:
    PulseDeviceType() : AudioIODeviceType ("PulseAudio")
    {
        auto& server = PulseServer::get();
        const PulseServer::Lock l (server);
        server.onDevicesChanged = [this] { triggerAsyncUpdate(); };
    }

    ~PulseDeviceType() override
    {
        {
            auto& server = PulseServer::get();
            const PulseServer::Lock l (server);
            server.onDevicesChanged = nullptr;
        }
        cancelPendingUpdate();
        stopTimer();
    }

    /** The sound server went away and is back: open streams have to be opened again.
        False if their devices aren't back yet; then it is called again when more appear. */
    std::function<bool()> onServerBack;

    void scanForDevices() override
    {
        PulseServer::get().makeVirtualMic();   // also after the sound server restarted
        inputs = list (true);
        outputs = list (false);
    }

    juce::StringArray getDeviceNames (bool wantInputs) const override
    {
        juce::StringArray names;
        for (auto& d : wantInputs ? inputs : outputs) names.add (d.name);
        return names;
    }

    int getDefaultDeviceIndex (bool forInput) const override
    {
        const auto id = PulseServer::get().defaultDevice (forInput);
        auto& all = forInput ? inputs : outputs;
        // Never the virtual mic itself: Clarus would listen to its own sound
        const auto own = [&] (int i) { return all.getReference (i).id == (forInput ? PulseServer::micId : PulseServer::sendId); };
        int first = -1;
        for (int i = all.size(); --i >= 0;)
        {
            if (own (i)) continue;
            if (all.getReference (i).id == id) return i;
            first = i;
        }
        return first;
    }

    int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
    {
        return device != nullptr ? getDeviceNames (asInput).indexOf (device->getName()) : -1;
    }

    bool hasSeparateInputsAndOutputs() const override { return true; }

    juce::AudioIODevice* createDevice (const juce::String& outputName, const juce::String& inputName) override
    {
        const auto in = idOf (inputs, inputName), out = idOf (outputs, outputName);
        if ((inputName.isNotEmpty() && in.isEmpty()) || (outputName.isNotEmpty() && out.isEmpty()) || (in.isEmpty() && out.isEmpty()))
            return nullptr;
        return new PulseDevice (inputName.isNotEmpty() ? inputName : outputName, in, out);
    }

private:
    static juce::Array<PulseServer::Device> list (bool wantInputs)
    {
        juce::Array<PulseServer::Device> all;
        std::map<juce::String, int> seen;
        const auto standard = PulseServer::get().defaultDevice (wantInputs);
        for (auto d : PulseServer::get().devices (wantInputs))
        {
            if (d.isMonitor) continue;   // what an output plays, not a mic
            // Two of the same headset have the same name: "Headset", "Headset (2)"
            if (const int n = ++seen[d.name]; n > 1) d.name << " (" << n << ")";
            // The default first, as on Windows: a new install starts with it
            all.insert (d.id == standard ? 0 : -1, d);
        }
        return all;
    }

    static juce::String idOf (const juce::Array<PulseServer::Device>& all, const juce::String& name)
    {
        for (auto& d : all) if (d.name == name) return d.id;
        return {};
    }

    void handleAsyncUpdate() override
    {
        if (! PulseServer::get().connect())
        {
            lost = true;
            startTimer (1000);   // the sound server is restarting: look again until it is back
            return;
        }
        stopTimer();
        scanForDevices();
        // Devices come back one by one: until the open ones are there, nobody is told, or
        // JUCE would switch to another mic. The next device to appear leads here again.
        if (lost && onServerBack && ! onServerBack()) return;
        lost = false;
        callDeviceChangeListeners();
    }

    void timerCallback() override { handleAsyncUpdate(); }

    bool lost = false;

    juce::Array<PulseServer::Device> inputs, outputs;
};

//==============================================================================
/** The default mic (see DefaultMic.h). Linux has one default, not one per role. */
class PulseMicSystem final : public MicSystem
{
public:
    juce::String cable() override { return isActive (PulseServer::micId) ? PulseServer::micId : ""; }
    juce::String current (int) override { return PulseServer::get().defaultDevice (true); }

    bool isActive (const juce::String& id) override
    {
        for (auto& d : PulseServer::get().devices (true)) if (d.id == id) return true;
        return false;
    }

    juce::String otherMic() override
    {
        for (auto& d : PulseServer::get().devices (true))
            if (! d.isMonitor && d.id != PulseServer::micId) return d.id;
        return {};
    }

    bool set (int, const juce::String& id) override { return PulseServer::get().setDefaultDevice (true, id); }
};

} // namespace clarus

#endif
