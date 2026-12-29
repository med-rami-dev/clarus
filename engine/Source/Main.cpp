// Clarus engine
//
// A small headless program that owns the audio devices and the DSP chain.
// The app (Tauri) starts it and talks to it with one JSON object per
// line: commands on stdin, events on stdout.
//
//   clarus_engine                      realtime mode (controlled over stdin)
//   clarus_engine --list-devices       print the audio devices as JSON and exit
//   clarus_engine --process in.wav out.wav [name=value ...]
//                                        run a file through the chain and exit
//   clarus_engine --rename-cable       name the VB-Cable devices "Clarus Mic" / "Clarus Send"
//   clarus_engine --restore-cable      put the original VB-Cable names back
//                                        (both need administrator rights; see CableNames.h)
//
// The mic can also be a phone running the Clarus Mic app, over Wi-Fi or USB
// (see PhoneMic.h): "open" with "source":"phone" takes the sound from it.

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include "DspChain.h"
#include "AppAudio.h"
#include "Monitor.h"
#include "TrackMix.h"
#include "AppRouter.h"
#include "CableNames.h"
#include "DefaultMic.h"
#include "PulseAudio.h"
#include "PhoneMic.h"
#include "AiLink.h"
#include "RoomCheck.h"
#include "VoicePreview.h"

#include <array>
#include <csignal>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

using namespace juce;

namespace
{

std::mutex stdoutLock;

void emit (const var& object)
{
    const auto line = JSON::toString (object, true);
    const std::lock_guard<std::mutex> lock (stdoutLock);
    std::cout << line.toRawUTF8() << '\n' << std::flush;
}

var makeEvent (const String& name)
{
    auto* o = new DynamicObject();
    o->setProperty ("event", name);
    return var (o);
}

void emitError (const String& message)
{
    auto e = makeEvent ("error");
    e.getDynamicObject()->setProperty ("message", message);
    emit (e);
}

float toDb (float gain) { return Decibels::gainToDecibels (gain, -100.0f); }

/** The Equalizer: "eq.<point>" is its gain; ".freq", ".q" and ".shape" (0 bell, 1 low shelf,
    2 high shelf) after that name are the rest of it. */
bool setEqPoint (clarus::ChainParams& p, const String& name, float value)
{
    const auto point = name.fromFirstOccurrenceOf (".", false, false).upToFirstOccurrenceOf (".", false, false);
    const auto what  = name.fromFirstOccurrenceOf (".", false, false).fromFirstOccurrenceOf (".", false, false);
    for (int i = 0; i < clarus::EqPoint::count; ++i)
    {
        if (point != clarus::EqPoint::names[i]) continue;
        auto& e = p.eq[i];
        if      (what.isEmpty())  e.db    = jlimit (-12.0f, 12.0f, value);
        else if (what == "freq")  e.hz    = jlimit (20.0f, 20000.0f, value);
        else if (what == "q")     e.q     = jlimit (0.2f, 10.0f, value);
        else if (what == "shape") e.shape = jlimit (0, 2, roundToInt (value));
        else return false;
        return true;
    }
    return false;
}

/** Applies one named setting to the chain. Returns false for unknown names. */
bool setParam (clarus::ChainParams& p, const String& name, const var& value)
{
    const auto f = [&] { return (float) (double) value; };
    const auto b = [&] { return (bool) value; };

    if      (name == "input.gain")        p.inputGainDb        = jlimit (-24.0f, 36.0f, f());
    else if (name == "output.gain")       p.outputGainDb       = jlimit (-24.0f, 24.0f, f());
    else if (name == "mute")              p.mute               = b();
    else if (name == "lowcut.enabled")    p.lowCutEnabled      = b();
    else if (name == "lowcut.freq")       p.lowCutHz           = jlimit (20.0f, 300.0f, f());
    else if (name == "lowcut.steep")      p.lowCutSteep        = b();
    else if (name == "gate.enabled")      p.gateEnabled        = b();
    else if (name == "gate.threshold")    p.gateThresholdDb    = jlimit (-80.0f, 0.0f, f());
    else if (name == "gate.range")        p.gateRangeDb        = jlimit (0.0f, 80.0f, f());
    else if (name == "chain.order")       p.order              = clarus::ChainOrder::parse (value.toString());
    else if (name == "hum.enabled")       p.humEnabled         = b();
    else if (name == "hum.freq")          p.humHz              = jlimit (40.0f, 70.0f, f());
    else if (name == "hum.harmonics")     p.humHarmonics       = jlimit (1, 12, (int) value);
    else if (name == "denoise.enabled")   p.denoiseEnabled     = b();
    else if (name == "denoise.mode")      p.denoiseMode        = jlimit (0, 2, (int) value);
    else if (name == "denoise.quality")   p.denoiseQuality     = jlimit (0, 1, (int) (double) value);
    else if (name == "denoise.test.vad")  p.denoiseTestVad     = f();
    else if (name == "denoise.amount")    p.denoiseAmount      = jlimit (0.0f, 1.0f, f());
    else if (name == "dereverb.enabled")  p.dereverbEnabled    = b();
    else if (name == "dereverb.amount")   p.dereverbAmount     = jlimit (0.0f, 1.0f, f());
    else if (name == "eq.enabled")        p.eqEnabled          = b();
    else if (name == "eq.harsh")          {}   // S sounds slider removed in 1.7.27; the De-esser does this
    else if (name.startsWith ("eq."))     { if (! setEqPoint (p, name, f())) return false; }
    else if (name == "color.enabled")     p.colorEnabled       = b();
    else if (name == "color.x")           p.colorX             = jlimit (-1.0f, 1.0f, f());
    else if (name == "color.y")           p.colorY             = jlimit (-1.0f, 1.0f, f());
    else if (name == "color.radio")       p.colorRadio         = jlimit (0.0f, 1.0f, f());
    else if (name == "color.room")        p.colorRoom          = jlimit (0.0f, 1.0f, f());
    else if (name == "color.pitch")       p.colorPitch         = jlimit (-4.0f, 4.0f, f());
    else if (name == "changer.enabled")   p.changerEnabled     = b();
    else if (name == "changer.effect")    p.changerEffect      = jlimit (0, 16, (int) f());   // 16 = an AI voice (AiVoice.h)
    else if (name == "aivoice.pitch")     p.aiVoicePitch       = jlimit (-24.0f, 24.0f, f());
    else if (name == "aivoice.target")    p.aiVoiceTarget      = jlimit (0.0f, 600.0f, f());
    else if (name == "aivoice.for")       p.aiVoiceFor         = jlimit (-1, 15, (int) f());
    else if (name == "aivoice.style")     p.aiVoiceStyle       = jlimit (0, 2, (int) f());
    else if (name == "changer.amount")    p.changerAmount      = jlimit (0.0f, 1.0f, f());
    else if (name == "deess.enabled")     p.deessEnabled       = b();
    else if (name == "deess.amount")      p.deessAmount        = jlimit (0.0f, 1.0f, f());
    else if (name == "comp.enabled")      p.compEnabled        = b();
    else if (name == "comp.threshold")    p.compThresholdDb    = jlimit (-60.0f, 0.0f, f());
    else if (name == "comp.ratio")        p.compRatio          = jlimit (1.0f, 20.0f, f());
    else if (name == "comp.attack")       p.compAttackMs       = jlimit (0.1f, 200.0f, f());
    else if (name == "comp.release")      p.compReleaseMs      = jlimit (10.0f, 2000.0f, f());
    else if (name == "comp.makeup")       p.compMakeupDb       = jlimit (0.0f, 24.0f, f());
    else if (name == "limiter.enabled")   p.limiterEnabled     = b();
    else if (name == "limiter.threshold") p.limiterThresholdDb = jlimit (-24.0f, 0.0f, f());
    else if (name == "limiter.release")   p.limiterReleaseMs   = jlimit (10.0f, 1000.0f, f());
    else return false;

    p.touch();
    return true;
}

//==============================================================================
/** Keeps the sound moving when the phone is the mic and no output is chosen
    ("None: meters and recording only"): with no audio device there is nothing
    else to call the engine 100 times a second. */
class SoftClock final : public Thread
{
public:
    explicit SoftClock (std::function<void (int)> onBlock) : Thread ("Clarus clock"), tick (std::move (onBlock)) {}
    ~SoftClock() override { stopThread (2000); }

    static constexpr double rate = 48000.0;
    static constexpr int block = 480;   // 10 ms

private:
    void run() override
    {
        double next = Time::getMillisecondCounterHiRes();
        while (! threadShouldExit())
        {
            tick (block);
            next += block * 1000.0 / rate;
            const double now = Time::getMillisecondCounterHiRes();
            if (next - now > 1.0)
                wait ((int) (next - now));
            else if (now - next > 200.0)
                next = now;   // fell far behind (PC busy): start counting again from now
        }
    }

    std::function<void (int)> tick;
};

//==============================================================================
class Engine final : private AudioIODeviceCallback,
                     private Timer
{
public:
    Engine()
    {
        formatManager.registerBasicFormats();
        writerThread.startThread();
        selectDeviceType();
        phoneServer.onChange = [this] (const clarus::PhoneState& s) { emit (describePhone (s)); };
        chain.aiVoice.report = [] (const var& e) { emit (e); };   // from the AI voice's own thread; emit is locked
    }

    ~Engine() override
    {
        stopTimer();
        stopRecording();
        closeMonitors();
        stopClock();
        deviceManager.removeAudioCallback (this);
        deviceManager.closeAudioDevice();
        phoneServer.onChange = nullptr;
        phoneServer.setEnabled (false, phonePort, {});
        writerThread.stopThread (2000);
    }

    //==========================================================================
    var describeDevices()
    {
        auto e = makeEvent ("devices");
        auto* o = e.getDynamicObject();

        Array<var> inputs, outputs;

        if (auto* type = deviceManager.getCurrentDeviceTypeObject())
        {
            type->scanForDevices();
            o->setProperty ("driver", type->getTypeName());
            for (auto& n : type->getDeviceNames (true))  inputs.add (n);
            for (auto& n : type->getDeviceNames (false)) outputs.add (n);

            const auto names = type->getDeviceNames (false);
            const int def = type->getDefaultDeviceIndex (false);
            if (isPositiveAndBelow (def, names.size()))
                o->setProperty ("defaultOutput", names[def]);
        }

        o->setProperty ("inputs", inputs);
        o->setProperty ("outputs", outputs);
        return e;
    }

    /** The phone mic: whether Clarus waits for the phone app, and which phone is connected. */
    var describePhone (const clarus::PhoneState& s) const
    {
        auto e = makeEvent ("phone");
        auto* o = e.getDynamicObject();
        o->setProperty ("enabled", s.enabled);
        o->setProperty ("listening", s.listening);
        o->setProperty ("connected", s.connected);
        o->setProperty ("port", phonePort);
        o->setProperty ("pc", SystemStats::getComputerName());
        Array<var> ips;
        for (auto& ip : clarus::PhoneMicServer::localAddresses()) ips.add (ip);
        o->setProperty ("addresses", ips);
        if (s.error.isNotEmpty())   o->setProperty ("error", s.error);
        if (s.connected)
        {
            o->setProperty ("device", s.device);
            o->setProperty ("via", s.via);
            o->setProperty ("address", s.address);
            o->setProperty ("rate", s.rate);
            o->setProperty ("format", s.format);
        }
        if (s.refusedDevice.isNotEmpty() || s.refusedReason.isNotEmpty())
        {
            o->setProperty ("refusedDevice", s.refusedDevice);
            o->setProperty ("refusedReason", s.refusedReason);
        }
        return e;
    }

    /** Programs that are playing sound right now, for the "App sound" list. */
    var describeApps()
    {
        auto e = makeEvent ("apps");
        auto* o = e.getDynamicObject();
        Array<var> names;

        for (auto& app : apps.listApps())
            names.add (app.exe);

        o->setProperty ("supported", clarus::AppMixer::isSupported());
        o->setProperty ("canMove", router.canMove());
        o->setProperty ("apps", names);
        Array<var> open;   // the programs with a voice profile of their own that are open now
        for (auto& name : openWatched) open.add (name);
        o->setProperty ("open", open);
        return e;
    }

    void setApps (const var& list)
    {
        Array<clarus::AppChoice> choices;

        if (auto* array = list.getArray())
            for (auto& item : *array)
                choices.add ({ item["exe"].toString(),
                               jlimit (-40.0f, 12.0f, (float) (double) item["gain"]),
                               (bool) item["enabled"],
                               jlimit (0, clarus::numAppTracks - 1, (int) item["track"]) });

        appChoices = choices;
        apps.setSelection (choices);
        applyRoutes();
    }

    /** Tells the window whether high quality noise removal (DeepFilterNet) is
        running. "missing": clarus_df.dll could not be loaded; "rate": the
        device does not run at 48 kHz, so the standard denoiser is used. */
    var describeHighQuality (bool failedToLoad)
    {
        auto e = makeEvent ("highQuality");
        auto* o = e.getDynamicObject();
        const bool wanted = chain.params.denoiseQuality.load() == 1;
        o->setProperty ("wanted", wanted);
        o->setProperty ("active", chain.isHighQualityActive());
        o->setProperty ("problem", failedToLoad ? "missing"
                                 : hqTooSlow ? "slow"
                                 : (wanted && running && ! chain.isVoiceModelAvailable()) ? "rate" : "");
        if (running.load())
            o->setProperty ("latencyMs", 1000.0 * (chain.getLatencySamples() + deviceLatency) / currentSampleRate);
        return e;
    }

    void handleCommand (const var& msg)
    {
        const String cmd = msg["cmd"].toString();

        if (cmd == "listDevices")       emit (describeDevices());
        else if (cmd == "open")         openDevices (msg);
        else if (cmd == "close")        closeDevices();
        else if (cmd == "monitor")      setMonitorList (msg["outputs"]);
        else if (cmd == "set")
        {
            const auto param = msg["param"].toString();
            const bool wantsHighQuality = param == "denoise.quality" && (int) (double) msg["value"] == 1;

            // DeepFilterNet loads before the setting changes, so the audio thread
            // never waits for it (loading takes a fraction of a second, once).
            const bool loaded = wantsHighQuality && chain.loadHighQuality();

            if (! setParam (chain.params, param, msg["value"]))
                emitError ("Unknown setting: " + param);
            else if (param == "denoise.quality")
            {
                hqTooSlow = false;   // a fresh pick gets a fresh try
                hqSlowTicks = 0;
                hqSlowCount = 0;
                chain.readHighQualitySlowFrames();
                emit (describeHighQuality (wantsHighQuality && ! loaded));
            }
        }
        else if (cmd == "aivoice.load")   loadAiVoice (msg);
        else if (cmd == "aivoice.unload") { chain.aiVoice.unload(); emit (aiVoiceEvent ("off")); }
        else if (cmd == "listApps")     { lookForWatched(); emit (describeApps()); }
        else if (cmd == "apps.watch")
        {
            watched.clear();
            if (auto* list = msg["names"].getArray())
                for (auto& n : *list) watched.addIfNotAlreadyThere (n.toString(), true);
            lookForWatched();
            emit (describeApps());
        }
        else if (cmd == "preview.start")
        {
            if (! running.load()) emitError ("Start the microphone first.");
            else voicePreview.start (currentSampleRate, msg.hasProperty ("seconds") ? jlimit (2.0, 10.0, (double) msg["seconds"]) : 5.0,
                                     chain.getLatencySamples());
        }
        else if (cmd == "preview.cancel") voicePreview.cancel();
        else if (cmd == "apps.set")     setApps (msg["apps"]);
        else if (cmd == "tracks.set")   setTracks (msg["tracks"], msg["streamer"]);
        else if (cmd == "record.start") startRecording (File (msg["path"].toString()), (bool) msg["raw"]);
        else if (cmd == "record.stop")  stopRecording();
        else if (cmd == "note.start")   startNote (File (msg["path"].toString()), msg.hasProperty ("seconds") ? (double) msg["seconds"] : 15.0);
        else if (cmd == "note.stop")    stopNote();
        else if (cmd == "roomcheck.start") startRoomCheck (msg.hasProperty ("seconds") ? (double) msg["seconds"] : 8.0);
        else if (cmd == "roomcheck.cancel") roomCheck.cancel();
        else if (cmd == "mic.default")
        {
            // The virtual mic as the Windows default mic, or the old default back
            const bool on = (bool) msg["on"];
            auto e = makeEvent ("defaultMic");
            e.getDynamicObject()->setProperty ("on", on);
            e.getDynamicObject()->setProperty ("ok", on ? defaultMic.use() : defaultMic.restore());
            emit (e);
        }
        else if (cmd == "testOutput")   testOutput (msg["output"].toString());
        else if (cmd == "outputs.reset")
        {
            // The app has already set every track back to Same as Windows
            auto e = makeEvent ("outputsReset");
            e.getDynamicObject()->setProperty ("ok", router.resetAllOutputs());
            emit (e);
            applyRoutes();
        }
        else if (cmd == "phone.set")
        {
            phonePort = jlimit (1024, 65535, msg.hasProperty ("port") ? (int) msg["port"] : clarus::PhoneMicServer::defaultPort);
            // The Clarus Mic APK sits next to the engine (engine-bin\phone-app\clarus-mic.apk)
            const auto apk = File::getSpecialLocation (File::currentExecutableFile)
                                 .getSiblingFile ("phone-app").getChildFile ("clarus-mic.apk");
            phoneServer.setEnabled ((bool) msg["enabled"], phonePort, msg["code"].toString(), apk);
            emit (describePhone (phoneServer.getState()));
        }
        else if (cmd == "phone.get")    emit (describePhone (phoneServer.getState()));
        // Voice commands: the mic goes to clarus_ai, which can hold it while you speak a command
        else if (cmd == "ai.connect")    aiLink.connect ((int) msg["port"]);
        else if (cmd == "ai.disconnect") aiLink.disconnect();
        else if (cmd == "ai.hideWord")   aiLink.setHideWord ((bool) msg["on"]);
        else if (cmd == "sound.play")
        {
            String err;
            if (! player.load (File (msg["path"].toString()), (float) (double) msg.getProperty ("volume", 0.8), err))
                emitError (err);
        }
        else if (cmd == "sound.stop")    player.stop();
        else if (cmd == "ping")         emit (makeEvent ("pong"));    // the app checks that the engine still answers
        else if (cmd == "quit")         MessageManager::getInstance()->stopDispatchLoop();
        else                            emitError ("Unknown command: " + cmd);
    }

private:
    //==========================================================================
    void selectDeviceType()
    {
       #if JUCE_LINUX
        auto pulse = std::make_unique<clarus::PulseDeviceType>();
        pulse->onServerBack = [this, type = pulse.get()]
        {
            if (! running.load()) return true;
            const auto input = lastOpen["input"].toString(), output = lastOpen["output"].toString();
            if ((! phoneSource.load() && ! type->getDeviceNames (true).contains (input))
                || (output.isNotEmpty() && ! type->getDeviceNames (false).contains (output)))
                return false;
            openDevices (var (lastOpen));
            return true;
        };
        const auto name = pulse->getTypeName();
        deviceManager.addAudioDeviceType (std::move (pulse));
        deviceManager.setCurrentAudioDeviceType (name, true);
        return;
       #endif

        // "Windows Audio" is JUCE's name for WASAPI shared mode, which lets the
        // mic stay usable by other programs. Elsewhere, take the first type.
        auto& types = deviceManager.getAvailableDeviceTypes();

        for (auto* t : types)
            if (t->getTypeName() == "Windows Audio")
            {
                deviceManager.setCurrentAudioDeviceType (t->getTypeName(), true);
                return;
            }

        if (! types.isEmpty())
            deviceManager.setCurrentAudioDeviceType (types.getFirst()->getTypeName(), true);
    }

    void openDevices (const var& msg)
    {
        closeDevices();
        lastOpen = msg;

        // The phone as the mic: no input device is opened, the sound comes from the network
        phoneSource = msg["source"].toString() == "phone";
        phoneDropouts = 0;
        if (phoneSource && msg["output"].toString().isEmpty())
        {
            startClock();
            return;
        }

        AudioDeviceManager::AudioDeviceSetup setup;
        setup.inputDeviceName  = msg["input"].toString();
        setup.outputDeviceName = msg["output"].toString();   // empty = no output, meters/recording only
        setup.sampleRate       = msg.hasProperty ("sampleRate") ? (double) msg["sampleRate"] : 0.0;   // 0 = device default
        setup.bufferSize       = msg.hasProperty ("bufferSize") ? (int) msg["bufferSize"] : 0;        // 0 = device default
        setup.useDefaultInputChannels  = false;
        setup.useDefaultOutputChannels = false;
        if (phoneSource)
            setup.inputDeviceName = {};
        else
            setup.inputChannels.setRange (0, 2, true);

        if (setup.outputDeviceName.isNotEmpty())
            setup.outputChannels.setRange (0, 2, true);

        if (setup.inputDeviceName.isEmpty() && ! phoneSource)
        {
            emitError ("No microphone selected");
            return;
        }

        // 48 kHz when the devices allow it: the voice model (RNNoise) and the High
        // quality denoiser only work at 48 kHz, so at 44.1 kHz the Standard denoiser
        // ran on its noise-profile stage alone and High quality couldn't run at all.
        // The device's own rate is the fallback.
        String error;
        if (setup.sampleRate <= 0.0)
        {
            auto at48 = setup;
            at48.sampleRate = 48000.0;
            error = deviceManager.setAudioDeviceSetup (at48, true);
            if (error.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr
                && std::abs (deviceManager.getCurrentAudioDevice()->getCurrentSampleRate() - 48000.0) > 1.0)
                error = "not at 48 kHz";
            if (error.isNotEmpty())
            {
                emitLog ("Audio devices can't run at 48 kHz (" + error + "); using their own rate");
                error = deviceManager.setAudioDeviceSetup (setup, true);
            }
        }
        else
        {
            error = deviceManager.setAudioDeviceSetup (setup, true);
        }

        if (error.isNotEmpty())
        {
            emitError ("Could not open the audio devices: " + error);
            return;
        }
        if (auto* dev = deviceManager.getCurrentAudioDevice())
            emitLog ("Audio opened at " + String ((int) dev->getCurrentSampleRate()) + " Hz, "
                     + String (dev->getCurrentBufferSizeSamples()) + " samples a block");

        deviceManager.addAudioCallback (this);
        startTimerHz (25);

        if (running.load())
        {
            applyMonitors();
            applyRoutes();
        }
    }

    //==========================================================================
    // Extra outputs the user listens on: "Hear myself" plays the cleaned voice
    // on one or more of them (headset and speakers, each with its own volume),
    // and each program track of the mixer can play on one of them too. A device
    // used by both is opened once and plays the mix of the two.

    struct MonitorChoice { String name; float gainDb; };

    /** `list` is [{ name, gain }]; an empty list turns Hear myself off. */
    void setMonitorList (const var& list)
    {
        monitorWanted.clear();

        if (auto* array = list.getArray())
            for (auto& item : *array)
            {
                const String name = item["name"].toString();
                bool duplicate = false;
                for (auto& w : monitorWanted) duplicate = duplicate || w.name == name;

                if (name.isNotEmpty() && ! duplicate && monitorWanted.size() < (int) monitors.size())
                    monitorWanted.add ({ name, jlimit (-40.0f, 12.0f, (float) (double) item["gain"]) });
            }

        if (running.load())
            applyMonitors();
        else
            emitMonitorState();
    }

    struct TrackChoice { float gainDb = 0.0f; bool mute = false, send = false, listen = false; String output;
                         bool stream = false; float streamGainDb = 0.0f; };

    /** True while the user listens to the stream mix on one of their outputs. The programs
        themselves are then turned down for the user, or each would be heard twice. */
    bool previewing() const { return slotOf (previewOutput) >= 0; }

    /** `list` is [{ gain, mute, send, listen, output, stream, streamGain }], one per program
        track. `streamer` is { on, output, preview }: streamer mode, where the stream mix
        goes ("" = the Clarus mic), and the output the user hears it on too ("" = none). */
    void setTracks (const var& list, const var& streamer)
    {
        streamerOn = (bool) streamer["on"];
        streamOutput = streamerOn ? streamer["output"].toString() : String();
        previewOutput = streamerOn ? streamer["preview"].toString() : String();

        if (auto* array = list.getArray())
            for (int t = 0; t < clarus::TrackMix::numTracks && t < array->size(); ++t)
            {
                const auto& item = array->getReference (t);
                auto& w = trackWanted[(size_t) t];
                w.gainDb = jlimit (-60.0f, 12.0f, (float) (double) item["gain"]);
                w.mute   = (bool) item["mute"];
                w.send   = (bool) item["send"];
                w.listen = (bool) item["listen"];
                w.output = item["output"].toString();
                w.stream = (bool) item["stream"];
                w.streamGainDb = jlimit (-60.0f, 0.0f, (float) (double) item["streamGain"]);
            }

        // Only a change of output devices needs devices opened or closed
        trackDevices.clear();
        for (auto& w : trackWanted)
            if (playsCopy (w))
                trackDevices.addIfNotAlreadyThere (w.output);

        if (running.load() && openDevicesWanted != listenDevices())
            applyMonitors();
        else
            updateMixRouting();

        applyRoutes();
    }

    /** How much the stream mix turns a track up to undo its programs' Windows volume. */
    float boostFor (const TrackChoice& w) const
    {
        if (! streamerOn || ! w.stream || ! clarus::AppMixer::isSupported())
            return 1.0f;
        if (w.mute || previewing())
            return 1.0f / clarus::quietGain;
        return w.gainDb >= -0.05f ? 1.0f : 1.0f / Decibels::decibelsToGain (w.gainDb, -100.0f);
    }

    /** The same for a sent track: only needed while the user listens to the stream, so
        others keep hearing it at the level the You fader sets. */
    float sendBoostFor (const TrackChoice& w) const
    {
        if (! previewing() || ! w.send || w.mute || ! clarus::AppMixer::isSupported())
            return 1.0f;
        return Decibels::decibelsToGain (jmin (0.0f, w.gainDb), -60.0f) / clarus::quietGain;
    }

    void sendStreamLevels()
    {
        for (int t = 0; t < clarus::TrackMix::numTracks; ++t)
        {
            const auto& w = trackWanted[(size_t) t];
            mix.setStream (t, streamerOn && w.stream ? Decibels::decibelsToGain (w.streamGainDb, -60.0f) : 0.0f,
                           boosts[(size_t) t].get());
            mix.setSendBoost (t, sendBoosts[(size_t) t].get());
        }
    }

    /** True when Clarus itself plays a copy of the track on its output. That is
        only needed where Windows cannot move the program there (see AppRouter.h). */
    bool playsCopy (const TrackChoice& w) const
    {
        return w.listen && w.output.isNotEmpty() && ! router.canMove();
    }

    /** Sets each program's own volume and output in Windows to match its track. */
    void applyRoutes()
    {
        std::array<clarus::TrackRoute, clarus::numAppTracks> routes;
        for (int t = 0; t < clarus::numAppTracks; ++t)
        {
            const auto& w = trackWanted[(size_t) t];
            routes[(size_t) t] = { w.listen ? w.output : String(), w.gainDb, w.mute || previewing(),
                                   (streamerOn && w.stream) || (previewing() && w.send && ! w.mute) };
            boosts[(size_t) t].lower (boostFor (w));
            sendBoosts[(size_t) t].lower (sendBoostFor (w));
        }
        sendStreamLevels();

        const auto states = router.update (apps.effectiveChoices(), routes,    // System sound spelled out
                                           clarus::systemSoundTrack (apps.userChoices()));
        for (size_t t = 0; t < boosts.size(); ++t)
        {
            boosts[t].raise (boostFor (trackWanted[t]), Time::getMillisecondCounterHiRes());
            sendBoosts[t].raise (sendBoostFor (trackWanted[t]), Time::getMillisecondCounterHiRes());
        }

        const auto checks = router.checkOutputs (apps.effectiveChoices(), routes);
        if (states != routeStates || checks != outputChecks)
        {
            routeStates = states;
            outputChecks = checks;
            emitMonitorState();
        }
    }

    /** Plays a short chime on one output, so the user can tell whether sound
        comes out there at all (speakers switched off, nothing in the socket,
        muted in Windows). Uses the same output slots as Hear myself. */
    void testOutput (const String& name)
    {
        auto e = makeEvent ("test");
        e.getDynamicObject()->setProperty ("output", name);

        const String mainOutput = deviceManager.getAudioDeviceSetup().outputDeviceName;
        String problem;
        if (! running.load())         problem = "off";
        else if (name.isEmpty())      problem = "missing";
        else if (name == mainOutput)  problem = "same";
        else
        {
            testName = name;
            testTicksLeft = 75;   // three seconds of meter ticks, then the slot is given back
            if (! listenDevices().contains (name) || slotOf (name) < 0)
                applyMonitors();

            const int slot = slotOf (name);
            if (slot < 0)
                problem = monitorProblems.getAllKeys().contains (name) ? monitorProblems[name] : String ("failed");
            else
            {
                testSamplesLeft.store (0);
                testSlot.store (slot);
                testSamplesLeft.store ((int) (currentSampleRate * 0.7));
            }
        }

        if (problem.isNotEmpty())
        {
            e.getDynamicObject()->setProperty ("problem", problem);
            if (testName.isNotEmpty() && slotOf (testName) < 0)
                endTest();
        }
        emit (e);
    }

    void endTest()
    {
        testSlot.store (-1);
        testSamplesLeft.store (0);
        if (testName.isEmpty())
            return;
        testName = {};
        if (running.load())
            applyMonitors();
    }

    /** Two soft notes, added to whatever plays on the test slot. Audio thread. */
    void addTestTone (float* left, float* right, int n)
    {
        int left0 = testSamplesLeft.load();
        if (left0 <= 0)
            return;

        const int total = (int) (currentSampleRate * 0.7);
        const int half = total / 2;
        for (int i = 0; i < n && left0 > 0; ++i, --left0)
        {
            const int pos = total - left0;
            const int inNote = pos % half;
            const double freq = pos < half ? 660.0 : 990.0;
            // 10 ms fade in, gentle fade out over the rest of the note
            const float env = (float) jmin (1.0, inNote / (0.01 * currentSampleRate)) * (1.0f - (float) inNote / (float) half);
            testPhase += MathConstants<double>::twoPi * freq / currentSampleRate;
            if (testPhase > MathConstants<double>::twoPi) testPhase -= MathConstants<double>::twoPi;
            const float v = 0.25f * env * (float) std::sin (testPhase);
            left[i] += v;
            right[i] += v;
        }
        testSamplesLeft.store (left0);
    }

    /** Every output something should play on: Hear myself's devices first, then the tracks'. */
    StringArray listenDevices() const
    {
        StringArray names;
        for (auto& w : monitorWanted) names.addIfNotAlreadyThere (w.name);
        for (auto& d : trackDevices)  names.addIfNotAlreadyThere (d);
        if (streamOutput.isNotEmpty()) names.addIfNotAlreadyThere (streamOutput);
        if (previewOutput.isNotEmpty()) names.addIfNotAlreadyThere (previewOutput);
        if (testName.isNotEmpty())    names.addIfNotAlreadyThere (testName);
        return names;
    }

    int slotOf (const String& name) const
    {
        if (name.isNotEmpty())
            for (size_t i = 0; i < monitors.size(); ++i)
                if (monitorNames[i] == name && monitors[i].isOpen())
                    return (int) i;
        return -1;
    }

    /** Tells the audio thread which slot plays what and how loud. Cheap: no device is touched. */
    void updateMixRouting()
    {
        testSlot.store (-1);   // found again below, in case slots moved
        for (size_t i = 0; i < monitors.size(); ++i)
        {
            float voice = 0.0f;
            if (monitorNames[i].isNotEmpty())
                for (auto& w : monitorWanted)
                    if (w.name == monitorNames[i])
                        voice = Decibels::decibelsToGain (w.gainDb, -60.0f);

            mix.setVoiceGain ((int) i, voice);
            mix.setSlotInUse ((int) i, monitorNames[i].isNotEmpty() && monitors[i].isOpen());
            if (monitorNames[i] == testName && testName.isNotEmpty() && monitors[i].isOpen())
                testSlot.store ((int) i);
        }

        mix.setStreamOutput (streamerOn && streamOutput.isEmpty(), slotOf (streamOutput));
        mix.setPreviewSlot (slotOf (previewOutput));
        sendStreamLevels();

        for (int t = 0; t < clarus::TrackMix::numTracks; ++t)
        {
            auto& w = trackWanted[(size_t) t];
            // The program's own volume in Windows does the level (AppRouter.h), so the mix
            // only switches the track on or off. A copy plays only where Windows cannot move it.
            const bool copy = playsCopy (w);
            mix.setTrack (t, clarus::AppMixer::isSupported() ? 0.0f : w.gainDb, w.mute, w.send, copy && ! previewing(), copy ? slotOf (w.output) : -1);
        }
    }

    /** Opens and closes outputs so they match what Hear myself and the tracks
        want. Outputs that stay are left running; only their volumes change. */
    void applyMonitors()
    {
        auto* type = deviceManager.getCurrentDeviceTypeObject();
        auto* main = deviceManager.getCurrentAudioDevice();
        const String mainOutput = deviceManager.getAudioDeviceSetup().outputDeviceName;
        const StringArray wanted = listenDevices();
        openDevicesWanted = wanted;
        monitorProblems.clear();

        {
            // The audio thread skips handing over sound while this runs
            const SpinLock::ScopedLockType sl (monitorLock);

            for (size_t i = 0; i < monitors.size(); ++i)
                if (monitorNames[i].isNotEmpty() && (! running.load() || ! wanted.contains (monitorNames[i])))
                {
                    mix.setSlotInUse ((int) i, false);
                    monitors[i].close();
                    monitorNames[i] = {};
                }

            if (running.load() && type != nullptr && main != nullptr)
            {
                const int block = jmax (64, main->getCurrentBufferSizeSamples());

                for (auto& name : wanted)
                {
                    // Playing it again on the device that already gets the voice would sound doubled
                    if (name == mainOutput)
                    {
                        monitorProblems.set (name, "same");
                        continue;
                    }

                    size_t slot = monitors.size();
                    for (size_t i = 0; i < monitors.size(); ++i)
                        if (monitorNames[i] == name) slot = i;

                    if (slot == monitors.size())
                    {
                        for (size_t i = 0; i < monitors.size() && slot == monitors.size(); ++i)
                            if (monitorNames[i].isEmpty()) slot = i;

                        if (slot == monitors.size())
                        {
                            monitorProblems.set (name, "full");
                            continue;
                        }

                        const auto error = monitors[slot].open (*type, name, currentSampleRate, block);
                        if (error.isNotEmpty())
                        {
                            emitError ("Could not play on " + name + ": " + error);
                            monitorProblems.set (name, "failed");
                            continue;
                        }
                        monitorNames[slot] = name;
                    }

                    monitors[slot].setGainDb (0.0f);   // volumes are applied in the mix
                }
            }

            updateMixRouting();
        }

        emitMonitorState();
    }

    void closeMonitors()
    {
        const SpinLock::ScopedLockType sl (monitorLock);
        for (size_t i = 0; i < monitors.size(); ++i)
        {
            mix.setSlotInUse ((int) i, false);
            monitors[i].close();
            monitorNames[i] = {};
        }
        updateMixRouting();
    }

    void emitMonitorState()
    {
        auto e = makeEvent ("monitor");
        auto* o = e.getDynamicObject();
        auto* main = deviceManager.getCurrentAudioDevice();
        Array<var> list;
        int worst = 0;

        for (auto& w : monitorWanted)
        {
            auto* d = new DynamicObject();
            d->setProperty ("name", w.name);
            bool on = false;
            for (size_t i = 0; i < monitors.size(); ++i)
                if (monitorNames[i] == w.name && monitors[i].isOpen())
                {
                    on = true;
                    worst = jmax (worst, monitors[i].getLatencySamples());
                }
            d->setProperty ("on", on);
            if (monitorProblems.getAllKeys().contains (w.name))
                d->setProperty ("reason", monitorProblems[w.name]);
            list.add (var (d));
        }

        o->setProperty ("devices", list);

        // Where each program track plays for the user
        Array<var> tracks;
        for (size_t t = 0; t < trackWanted.size(); ++t)
        {
            auto& w = trackWanted[t];
            auto* d = new DynamicObject();
            d->setProperty ("output", w.output);

            if (playsCopy (w))
            {
                d->setProperty ("on", slotOf (w.output) >= 0);
                d->setProperty ("copy", true);
                if (monitorProblems.getAllKeys().contains (w.output))
                    d->setProperty ("reason", monitorProblems[w.output]);
            }
            else
            {
                const auto state = t < routeStates.size() ? routeStates[t] : clarus::RouteState::none;
                d->setProperty ("on", state == clarus::RouteState::moved);
                if (state != clarus::RouteState::none)
                    d->setProperty ("reason", clarus::routeStateName (state));

                // Why the output may still be silent
                const auto& check = outputChecks[t];
                if (check.muted) d->setProperty ("outputMuted", true);
                if (check.volume >= 0) d->setProperty ("outputVolume", check.volume);
                if (! check.elsewhere.isEmpty())
                {
                    Array<var> away;
                    for (auto& exe : check.elsewhere) away.add (exe);
                    d->setProperty ("elsewhere", away);
                }
            }
            tracks.add (var (d));
        }
        o->setProperty ("tracks", tracks);

        // Where the stream mix goes, when that is not the Clarus mic
        auto* stream = new DynamicObject();
        stream->setProperty ("on", slotOf (streamOutput) >= 0);
        if (streamOutput.isNotEmpty() && monitorProblems.getAllKeys().contains (streamOutput))
            stream->setProperty ("reason", monitorProblems[streamOutput]);
        stream->setProperty ("preview", previewing());
        if (previewOutput.isNotEmpty() && monitorProblems.getAllKeys().contains (previewOutput))
            stream->setProperty ("previewReason", monitorProblems[previewOutput]);
        o->setProperty ("stream", var (stream));

        if (main != nullptr && worst > 0)
            o->setProperty ("latencyMs", roundToInt (1000.0 * (chain.getLatencySamples()
                                                                 + main->getInputLatencyInSamples()
                                                                 + main->getCurrentBufferSizeSamples()
                                                                 + worst) / currentSampleRate));
        emit (e);
    }

    void startClock()
    {
        stopClock();
        startAudio (SoftClock::rate, SoftClock::block, "Phone mic", 0, 0);
        clock = std::make_unique<SoftClock> ([this] (int n) { processAudio (nullptr, 0, nullptr, 0, n); });
        clock->startThread (Thread::Priority::highest);
        startTimerHz (25);
    }

    void stopClock()
    {
        if (clock != nullptr)
        {
            clock->stopThread (2000);
            clock.reset();
        }
    }

    void closeDevices()
    {
        stopTimer();
        stopClock();
        stopRecording();
        testName = {};
        testSlot.store (-1);
        testSamplesLeft.store (0);
        closeMonitors();
        deviceManager.removeAudioCallback (this);
        deviceManager.closeAudioDevice();
        apps.stop();
        applyRoutes();   // nobody hears the stream now, so programs turned down for that come back

        if (running.exchange (false))
            emit (makeEvent ("stopped"));
    }

    //==========================================================================
    /** Opens a mono 24-bit WAV writer that is fed from the audio thread. */
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> openWriter (const File& file)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();

        auto stream = file.createOutputStream();
        if (stream == nullptr)
            return nullptr;

        WavAudioFormat wav;
        std::unique_ptr<AudioFormatWriter> writer (wav.createWriterFor (stream.get(), currentSampleRate, 1, 24, {}, 0));
        if (writer == nullptr)
            return nullptr;

        stream.release();   // the writer owns the stream now
        return std::make_unique<AudioFormatWriter::ThreadedWriter> (writer.release(), writerThread, 65536);
    }

    void startRecording (const File& file, bool alsoRaw)
    {
        stopRecording();

        if (! running.load())
        {
            emitError ("Start the microphone before recording");
            return;
        }

        auto cleaned = openWriter (file);

        if (cleaned == nullptr)
        {
            emitError ("Could not write to " + file.getFullPathName());
            return;
        }

        // Optionally keep the untouched mic next to it, as "<name> raw.wav",
        // so the two can be compared when something sounds wrong.
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> raw;
        if (alsoRaw)
            raw = openWriter (file.getSiblingFile (file.getFileNameWithoutExtension() + " raw.wav"));

        {
            const ScopedLock sl (writerLock);
            threadedWriter = std::move (cleaned);
            rawWriter = std::move (raw);
        }

        auto e = makeEvent ("recording");
        e.getDynamicObject()->setProperty ("path", file.getFullPathName());
        emit (e);
    }

    // "Clarus, take note": a short voice note of the mic as it comes in (the mic is
    // muted for your friends meanwhile, so this is taken before mute and effects).
    void startNote (const File& file, double seconds)
    {
        stopNote();
        if (! running.load()) { emitError ("Start the microphone before taking a note"); return; }
        file.getParentDirectory().createDirectory();
        auto w = openWriter (file);
        if (w == nullptr) { emitError ("Could not write to " + file.getFullPathName()); return; }
        {
            const ScopedLock sl (writerLock);
            noteWriter = std::move (w);
            noteLeft = (int64) (jlimit (1.0, 120.0, seconds) * currentSampleRate);
            notePath = file.getFullPathName();
        }
        auto e = makeEvent ("noteStarted");
        e.getDynamicObject()->setProperty ("path", file.getFullPathName());
        emit (e);
    }

    // "Check my room": keep the mic's sound for a few seconds, then work out the echo.
    void startRoomCheck (double seconds)
    {
        if (! running.load())
        {
            auto e = makeEvent ("roomcheck.done");
            e.getDynamicObject()->setProperty ("ok", false);
            e.getDynamicObject()->setProperty ("message", "Start the microphone first.");
            emit (e);
            return;
        }
        roomCheck.start (currentSampleRate, jlimit (4.0, 15.0, seconds));
        roomTicks = 0;
        emit (makeEvent ("roomcheck.started"));
    }

    /** Timer: how far the room check is, and once it has heard enough, the result
        (the analysis takes a few milliseconds, so it runs right here). */
    void updateRoomCheck()
    {
        if (! roomCheck.isActive()) return;
        if (! roomCheck.isFull())
        {
            if (++roomTicks % 5 == 0)
            {
                auto e = makeEvent ("roomcheck.progress");
                e.getDynamicObject()->setProperty ("seconds", roundToInt (roomCheck.secondsHeard() * 10.0) / 10.0);
                emit (e);
            }
            return;
        }
        const auto r = roomCheck.analyse();
        roomCheck.cancel();
        auto e = makeEvent ("roomcheck.done");
        auto* o = e.getDynamicObject();
        o->setProperty ("ok", r.ok);
        o->setProperty ("littleEcho", r.littleEcho);
        o->setProperty ("amount", roundToInt (r.amount * 100.0f) / 100.0);
        o->setProperty ("voiceSeconds", roundToInt (r.voiceSeconds * 10.0f) / 10.0);
        o->setProperty ("message", r.message);
        emit (e);
        emitLog ("Room check: " + String (r.voiceSeconds, 1) + " s of talking, model overshoot "
                 + String (r.overshootDry * 100.0f, 1) + " % / " + String (r.overshootQuarter * 100.0f, 1)
                 + " %, " + (r.ok ? (r.littleEcho ? String ("little echo, Room echo not needed") : "Room echo strength " + String (roundToInt (r.amount * 100.0f)) + " %") : String ("no result")));
    }

    /** Timer: the voice preview has enough sound: hand both versions to the app. */
    void updateVoicePreview()
    {
        if (! voicePreview.isFull()) return;
        auto e = makeEvent ("preview");
        auto* o = e.getDynamicObject();
        o->setProperty ("rate", voicePreview.sampleRate());
        o->setProperty ("raw", voicePreview.rawData());
        o->setProperty ("clean", voicePreview.cleanData());
        voicePreview.cancel();
        emit (e);
    }

    /** Looks which of the programs that have a voice profile are open. True when it changed. */
    bool lookForWatched()
    {
       #if JUCE_WINDOWS
        const auto now = clarus::detail::openPrograms (watched);
        if (now == openWatched) return false;
        openWatched = now;
        return true;
       #else
        return false;
       #endif
    }

    void stopNote()
    {
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> finished;
        String path;
        {
            const ScopedLock sl (writerLock);
            finished = std::move (noteWriter);
            path = notePath;
            noteLeft = 0;
        }
        if (finished != nullptr)
        {
            finished.reset();
            auto e = makeEvent ("noteSaved");
            e.getDynamicObject()->setProperty ("path", path);
            emit (e);
        }
    }

    void stopRecording()
    {
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> finished, finishedRaw;

        {
            const ScopedLock sl (writerLock);
            finished = std::move (threadedWriter);
            finishedRaw = std::move (rawWriter);
        }

        finishedRaw.reset();

        if (finished != nullptr)
        {
            finished.reset();   // flushes and closes the file
            emit (makeEvent ("recordingStopped"));
        }
    }

    //==========================================================================
    void audioDeviceAboutToStart (AudioIODevice* device) override
    {
        startAudio (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples(),
                    phoneSource ? String ("Phone mic") : device->getName(),
                    phoneSource ? 0 : device->getInputLatencyInSamples(), device->getOutputLatencyInSamples());
    }

    void startAudio (double rate, int deviceBlock, const String& name, int inputLatency, int outputLatency)
    {
        currentSampleRate = rate;
        const int blockSize = jmax (64, deviceBlock);
        phoneBuffer.prepare (currentSampleRate);

        // voice, left and right of the mix, untouched mic, then each program track (left, right), then a listen mix
        scratch.setSize (scratchChannels, jmax (8192, blockSize * 2), false, true, true);
        chain.prepare (currentSampleRate, scratch.getNumSamples());
        apps.prepare (currentSampleRate);
        aiLink.prepare (currentSampleRate);
        player.prepare (currentSampleRate);
        outLimiterL.prepare (currentSampleRate);
        outLimiterR.prepare (currentSampleRate);
        outLimiterL.setThresholdDb (-0.5f);
        outLimiterR.setThresholdDb (-0.5f);
        streamLimiterL.prepare (currentSampleRate);
        streamLimiterR.prepare (currentSampleRate);
        streamLimiterL.setThresholdDb (-0.5f);
        streamLimiterR.setThresholdDb (-0.5f);
        previewLimiterL.prepare (currentSampleRate);
        previewLimiterR.prepare (currentSampleRate);
        previewLimiterL.setThresholdDb (-0.5f);
        previewLimiterR.setThresholdDb (-0.5f);
        running = true;

        auto e = makeEvent ("started");
        auto* o = e.getDynamicObject();
        o->setProperty ("device", name);
        o->setProperty ("phone", phoneSource.load());
        o->setProperty ("sampleRate", currentSampleRate);
        o->setProperty ("bufferSize", blockSize);
        o->setProperty ("voiceModel", chain.isVoiceModelAvailable());
        o->setProperty ("highQuality", chain.isHighQualityActive());
        deviceLatency = inputLatency + outputLatency + blockSize;
        o->setProperty ("latencyMs", 1000.0 * (chain.getLatencySamples() + deviceLatency) / currentSampleRate);
        emit (e);
    }

    void audioDeviceStopped() override {}

    void audioDeviceError (const String& message) override
    {
        emitError ("Audio device error: " + message);
    }

    void audioDeviceIOCallbackWithContext (const float* const* input, int numInputs,
                                           float* const* output, int numOutputs,
                                           int numSamples,
                                           const AudioIODeviceCallbackContext&) override
    {
        processAudio (input, numInputs, output, numOutputs, numSamples);
    }

    /** One block of sound, from the device's callback or (phone with no output) the soft clock. */
    void processAudio (const float* const* input, int numInputs, float* const* output, int numOutputs, int numSamples)
    {
        ScopedNoDenormals noDenormals;

        int done = 0;
        while (done < numSamples)
        {
            const int n = jmin (numSamples - done, scratch.getNumSamples());
            auto* mono = scratch.getWritePointer (0);

            // Mix whatever input channels the mic offers down to mono, or take the phone's sound
            FloatVectorOperations::clear (mono, n);
            int used = 0;

            if (phoneSource.load())
                phoneBuffer.read (mono, n);
            else
                for (int ch = 0; ch < numInputs; ++ch)
                    if (input[ch] != nullptr)
                    {
                        FloatVectorOperations::add (mono, input[ch] + done, n);
                        ++used;
                    }

            if (used > 1)
                FloatVectorOperations::multiply (mono, 1.0f / (float) used, n);

            // Keep an untouched copy for the optional raw recording
            auto* rawCopy = scratch.getWritePointer (3);
            FloatVectorOperations::copy (rawCopy, mono, n);

            aiLink.push (rawCopy, n);       // voice commands hear the mic before any effect
            roomCheck.push (rawCopy, n);    // "Check my room" hears it before any effect too
            chain.process (mono, n);
            voicePreview.push (rawCopy, mono, n);
            aiLink.applyHold (mono, n);      // held while a command is spoken
            player.mixInto (mono, n);        // "Clarus, play <sound>"

            {
                const ScopedTryLock sl (writerLock);
                if (sl.isLocked())
                {
                    if (threadedWriter != nullptr)
                        threadedWriter->write (scratch.getArrayOfReadPointers(), n);   // the writer is mono: it takes channel 0, the voice

                    if (rawWriter != nullptr)
                    {
                        const float* rawChannel[] = { rawCopy };
                        rawWriter->write (rawChannel, n);
                    }

                    if (noteWriter != nullptr && noteLeft > 0)
                    {
                        const float* rawChannel[] = { rawCopy };
                        const int take = (int) jmin ((int64) n, noteLeft);
                        noteWriter->write (rawChannel, take);
                        noteLeft -= take;
                        if (noteLeft <= 0) noteDone = true;
                    }
                }
            }

            // Sound from programs, one stereo pair per mixer track
            float* trackL[clarus::TrackMix::numTracks];
            float* trackR[clarus::TrackMix::numTracks];
            for (int t = 0; t < clarus::TrackMix::numTracks; ++t)
            {
                trackL[t] = scratch.getWritePointer (firstTrackChannel + 2 * t);
                trackR[t] = scratch.getWritePointer (firstTrackChannel + 2 * t + 1);
                FloatVectorOperations::clear (trackL[t], n);
                FloatVectorOperations::clear (trackR[t], n);
            }
            const unsigned activeTracks = apps.mixTracks (trackL, trackR, n);
            mix.beginBlock (trackL, trackR, activeTracks, n);

            // What others hear: the voice on both sides, plus the tracks that are sent, in stereo.
            auto* left  = scratch.getWritePointer (1);
            auto* right = scratch.getWritePointer (2);
            FloatVectorOperations::copy (left, mono, n);
            FloatVectorOperations::copy (right, mono, n);

            if (mix.addSends (left, right, trackL, trackR, activeTracks, n))
                for (int i = 0; i < n; ++i)   // voice plus music can add up past full scale
                {
                    left[i]  = outLimiterL.process (left[i]);
                    right[i] = outLimiterR.process (right[i]);
                }

            // What the user hears on each extra output: their voice and/or the tracks played there
            {
                const SpinLock::ScopedTryLockType sl (monitorLock);
                if (sl.isLocked())
                {
                    auto* listenL = scratch.getWritePointer (scratchChannels - 2);
                    auto* listenR = scratch.getWritePointer (scratchChannels - 1);

                    for (size_t i = 0; i < monitors.size(); ++i)
                        if (mix.slotInUse ((int) i))
                        {
                            mix.buildListen ((int) i, mono, trackL, trackR, activeTracks, listenL, listenR, n);
                            if ((int) i == mix.getStreamSlot())
                                for (int s = 0; s < n; ++s)
                                {
                                    listenL[s] = streamLimiterL.process (listenL[s]);
                                    listenR[s] = streamLimiterR.process (listenR[s]);
                                }
                            else if ((int) i == mix.getPreviewSlot())
                                for (int s = 0; s < n; ++s)
                                {
                                    listenL[s] = previewLimiterL.process (listenL[s]);
                                    listenR[s] = previewLimiterR.process (listenR[s]);
                                }
                            if ((int) i == testSlot.load())
                                addTestTone (listenL, listenR, n);
                            monitors[i].push (listenL, listenR, n);
                        }
                }
            }

            for (int ch = 0; ch < numOutputs; ++ch)
                if (output[ch] != nullptr)
                    FloatVectorOperations::copy (output[ch] + done, ch == 1 ? right : left, n);

            done += n;
        }
    }

    /** The High quality denoiser runs on the audio thread. A frame that takes over
        6 ms (of the 10 ms it has) risks a gap in the sound, which is heard as cut
        words and buzzing. Once a second, slow frames are written to clarus.log. If
        5 of the last 10 seconds had more than 3 slow frames each, Clarus goes back
        to Standard and says so, rather than keep breaking up the voice. */
    /** An AI voice (RVC): the app sends the files to use; the engine loads them on its own
        thread and reports "loading", "ready" (with the delay) or "error" as "aivoice" events. */
    void loadAiVoice (const var& msg)
    {
        clarus::AiVoiceSettings s;
        s.voice  = msg["voice"].toString();
        s.index  = msg["index"].toString();
        s.hubert = msg["hubert"].toString();
        s.rmvpe  = msg["rmvpe"].toString();
        const auto device = msg["device"].toString();
        s.device = device == "gpu" ? 1 : device == "cpu" ? 2 : 0;
        s.chunkSec = msg.hasProperty ("chunk") ? jlimit (0.04, 0.5, (double) msg["chunk"]) : 0.12;
        for (auto* f : { &s.voice, &s.hubert, &s.rmvpe })
            if (! File::isAbsolutePath (*f) || ! File (*f).existsAsFile())
            {
                emit (aiVoiceEvent ("error", "A file the AI voice needs is missing: " + *f));
                return;
            }
        if (s.index.isNotEmpty() && ! File (s.index).existsAsFile())
            s.index.clear();
        aiSlowTicks = 0;
        aiSlowSeconds = 0;
        emitLog ("AI voice: loading " + File (s.voice).getFileName() + " (" + (device.isEmpty() ? String ("auto") : device)
                 + ", " + String (s.chunkSec, 2) + " s chunks)");
        chain.aiVoice.load (s);
    }

    static var aiVoiceEvent (const String& state, const String& message = {})
    {
        auto e = makeEvent ("aivoice");
        e.getDynamicObject()->setProperty ("state", state);
        if (message.isNotEmpty()) e.getDynamicObject()->setProperty ("message", message);
        return e;
    }

    /** Once a second: if the AI voice ran dry (the PC can't convert chunks as fast as they
        come), log it, and after 3 such seconds in a row tell the app, which suggests a
        longer delay or the other device. */
    void checkAiVoiceSpeed()
    {
        if (++aiSlowTicks < 25) return;
        aiSlowTicks = 0;
        const int slow = chain.aiVoice.readSlowChunks();
        const int dry = chain.aiVoice.readUnderruns();
        if (chain.aiVoice.getState() != clarus::AiVoice::State::ready) return;
        if (slow > 0 || dry > 0)
            emitLog ("AI voice: " + String (slow) + " slow chunk(s), ran dry " + String (dry) + " time(s) in the last second");
        aiSlowSeconds = dry > 0 ? aiSlowSeconds + 1 : 0;
        if (aiSlowSeconds == 3)
            emit (aiVoiceEvent ("slow"));

        // The key the voice runs at, when it follows the speaker by itself (Clarus's ready voices)
        const float key = chain.aiVoice.currentKey();
        if (key != aiSentKey)
        {
            aiSentKey = key;
            auto e = aiVoiceEvent ("key");
            e.getDynamicObject()->setProperty ("key", key);
            emit (e);
            emitLog ("AI voice: key " + String (key, 0));
        }
    }
    float aiSentKey = 1000.0f;

    void checkHighQualitySpeed()
    {
        hqSlowCount += chain.readHighQualitySlowFrames();
        if (++hqSlowTicks < 25) return;   // the timer runs 25 times a second
        const int slow = hqSlowCount;
        hqSlowTicks = 0;
        hqSlowCount = 0;
        hqSlowHistory = (hqSlowHistory << 1) & 0x3ff;
        if (! chain.isHighQualityActive()) return;
        if (slow > 0)
            emitLog ("High quality denoiser: " + String (slow) + " slow frame" + (slow == 1 ? "" : "s")
                     + " (over 6 ms) in the last second");
        if (slow > 3) hqSlowHistory |= 1;
        int badSeconds = 0;
        for (int b = 0; b < 10; ++b) badSeconds += (hqSlowHistory >> b) & 1;
        if (badSeconds >= 5)
        {
            emitLog ("High quality denoiser too slow on this PC; switched to Standard");
            hqSlowHistory = 0;
            hqTooSlow = true;
            chain.params.denoiseQuality.store (0);
            emit (describeHighQuality (false));
        }
    }

    void emitLog (const String& text)
    {
        auto e = makeEvent ("log");
        e.getDynamicObject()->setProperty ("message", text);
        emit (e);
    }

    void timerCallback() override
    {
        if (noteDone.exchange (false)) stopNote();   // the note reached its length
        updateRoomCheck();
        updateVoicePreview();
        auto e = makeEvent ("meters");
        auto* o = e.getDynamicObject();
        o->setProperty ("in",  roundToInt (toDb (chain.readInputPeak())  * 10.0f) / 10.0);
        o->setProperty ("out", roundToInt (toDb (chain.readOutputPeak()) * 10.0f) / 10.0);
        o->setProperty ("gr",  roundToInt (chain.readGainReductionDb()   * 10.0f) / 10.0);
        if (chain.params.gateEnabled.load())
            o->setProperty ("gate", roundToInt (chain.readGateReductionDb() * 10.0f) / 10.0);
        // Each program track's level after its volume (but before its mute), and the loudest of them
        Array<var> trackLevels, streamLevels;
        float loudest = 0.0f;
        for (int t = 0; t < clarus::TrackMix::numTracks; ++t)
        {
            const float peak = apps.readPeak (t);
            const float level = peak * mix.getLevel (t);
            streamLevels.add (roundToInt (toDb (peak * mix.getStreamLevel (t)) * 10.0f) / 10.0);
            loudest = jmax (loudest, level);
            trackLevels.add (roundToInt (toDb (level) * 10.0f) / 10.0);
        }
        o->setProperty ("tracks", trackLevels);
        if (streamerOn)
            o->setProperty ("stream", streamLevels);
        o->setProperty ("apps", roundToInt (toDb (loudest) * 10.0f) / 10.0);
        o->setProperty ("voice", roundToInt (chain.readSpeech() * 100.0f) / 100.0);
        if (phoneSource.load())
        {
            o->setProperty ("phoneDelayMs", phoneBuffer.delayMs());
            phoneDropouts += phoneBuffer.takeDropouts();
            o->setProperty ("phoneDropouts", phoneDropouts);
        }

        if (testName.isNotEmpty() && --testTicksLeft <= 0)
            endTest();

        bool boostChanged = false;
        for (auto* list : { &boosts, &sendBoosts })
            for (auto& b : *list)
                boostChanged = b.tick (Time::getMillisecondCounterHiRes()) || boostChanged;
        if (boostChanged)
            sendStreamLevels();

        checkHighQualitySpeed();
        checkAiVoiceSpeed();

        // Every two seconds, look for chosen programs that started or quit
        if (++ticksSinceAppRefresh >= 50)
        {
            ticksSinceAppRefresh = 0;
            apps.refresh();
            applyRoutes();
            if (lookForWatched())
                emit (describeApps());

            for (size_t i = 0; i < monitors.size(); ++i)
                if (monitors[i].takeErrorFlag())
                {
                    const String lost = monitorNames[i];
                    {
                        const SpinLock::ScopedLockType sl (monitorLock);
                        mix.setSlotInUse ((int) i, false);
                        monitors[i].close();
                        monitorNames[i] = {};
                        updateMixRouting();
                    }
                    monitorProblems.set (lost, "failed");
                    applyRoutes();
                    emitError ("Lost " + lost + ", which you were listening on.");
                    emitMonitorState();
                }

            if (apps.takeFailureFlag())
                emitError ("Windows would not let Clarus capture one of the chosen programs.");
        }

        // Live spectrum of the raw mic and of the cleaned result
        float bands[clarus::SpectrumTap::numBands];
        Array<var> specIn, specOut;

        chain.spectrumIn.analyse (spectrumFft, currentSampleRate, bands, spectrumScratch.data());
        for (auto db : bands) specIn.add (roundToInt (db));

        chain.spectrumOut.analyse (spectrumFft, currentSampleRate, bands, spectrumScratch.data());
        for (auto db : bands) specOut.add (roundToInt (db));

        o->setProperty ("specIn", specIn);
        o->setProperty ("specOut", specOut);
        emit (e);
    }

    //==========================================================================
    AudioDeviceManager deviceManager;
    var lastOpen;                           // the last "open" command, to open again after the sound server restarts
    AudioFormatManager formatManager;
    clarus::DspChain chain;
    clarus::AiLink aiLink;
    clarus::SoundPlayer player;
    clarus::AppMixer apps;
    clarus::AppRouter router;               // each program's own volume and output in Windows
   #if JUCE_LINUX
    using SystemMics = clarus::PulseMicSystem;
   #else
    using SystemMics = clarus::WindowsMicSystem;
   #endif
    clarus::DefaultMic defaultMic { std::make_unique<SystemMics>(), clarus::DefaultMic::journalFile() };   // puts the old default back when it goes
    Array<clarus::AppChoice> appChoices;
    std::array<clarus::RouteState, clarus::numAppTracks> routeStates {};
    std::array<clarus::OutputCheck, clarus::numAppTracks> outputChecks {};
    String testName;                        // output playing the test chime ("" = none)
    int testTicksLeft = 0;
    // High quality denoiser speed check (see checkHighQualitySpeed)
    int hqSlowTicks = 0, hqSlowCount = 0, hqSlowHistory = 0;
    int aiSlowTicks = 0, aiSlowSeconds = 0;   // AI voice speed check (see checkAiVoiceSpeed)
    bool hqTooSlow = false;
    std::atomic<int> testSlot { -1 }, testSamplesLeft { 0 };
    double testPhase = 0.0;                 // audio thread only
    std::array<clarus::Monitor, clarus::TrackMix::maxSlots> monitors;
    std::array<String, clarus::TrackMix::maxSlots> monitorNames;   // which device each slot is playing on ("" = free)
    Array<MonitorChoice> monitorWanted;     // Hear myself
    std::array<TrackChoice, clarus::TrackMix::numTracks> trackWanted;
    bool streamerOn = false;                // streamer mode: a second mix with its own volumes
    String streamOutput;                    // where the stream mix plays ("" = the Clarus mic)
    std::array<clarus::BoostDelay, clarus::TrackMix::numTracks> boosts, sendBoosts;
    String previewOutput;                   // where the user listens to the stream mix ("" = not listening)
    StringArray openDevicesWanted;          // the outputs applyMonitors() last worked with
    StringArray trackDevices;               // outputs the tracks are listened on
    StringPairArray monitorProblems;        // device name -> "same", "full" or "failed"
    clarus::TrackMix mix;
    static constexpr int firstTrackChannel = 4;
    static constexpr int scratchChannels = firstTrackChannel + 2 * clarus::TrackMix::numTracks + 2;
    SpinLock monitorLock;
    clarus::Limiter outLimiterL, outLimiterR, streamLimiterL, streamLimiterR, previewLimiterL, previewLimiterR;
    int ticksSinceAppRefresh = 0;
    AudioBuffer<float> scratch;
    double currentSampleRate = 48000.0;
    int deviceLatency = 0;   // input + output latency and one block, in samples (for the delay shown in the window)
    dsp::FFT spectrumFft { clarus::SpectrumTap::fftOrder };
    std::vector<float> spectrumScratch = std::vector<float> ((size_t) clarus::SpectrumTap::fftSize * 2, 0.0f);
    std::atomic<bool> running { false };

    // The phone mic (PhoneMic.h)
    clarus::PhoneBuffer phoneBuffer;
    clarus::PhoneMicServer phoneServer { phoneBuffer };
    int phonePort = clarus::PhoneMicServer::defaultPort;
    std::atomic<bool> phoneSource { false };
    int phoneDropouts = 0;
    std::unique_ptr<SoftClock> clock;

    TimeSliceThread writerThread { "Clarus recorder" };
    CriticalSection writerLock;
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> threadedWriter, rawWriter, noteWriter;
    clarus::RoomCheck roomCheck;
    clarus::VoicePreview voicePreview;
    StringArray watched, openWatched;       // programs with a voice profile of their own, and which of them are open
    int roomTicks = 0;
    int64 noteLeft = 0;
    String notePath;
    std::atomic<bool> noteDone { false };
};

//==============================================================================
int processFile (const StringArray& args)
{
    const File inFile  = File::getCurrentWorkingDirectory().getChildFile (args[1]);
    const File outFile = File::getCurrentWorkingDirectory().getChildFile (args[2]);

    AudioFormatManager formats;
    formats.registerBasicFormats();

    std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (inFile));

    if (reader == nullptr)
    {
        std::cerr << "Cannot read " << inFile.getFullPathName() << std::endl;
        return 1;
    }

    clarus::DspChain chain;
    clarus::AiVoiceSettings ai;   // aivoice.voice=... aivoice.hubert=... aivoice.rmvpe=... (with changer.effect=16)
    bool aiRealtime = false;      // aivoice.realtime=true: use the live worker thread, fed at real-time pace (a test)

    for (int i = 3; i < args.size(); ++i)
    {
        const auto name  = args[i].upToFirstOccurrenceOf ("=", false, false);
        const auto value = args[i].fromFirstOccurrenceOf ("=", false, false);

        if (name == "aivoice.voice")  { ai.voice  = value; continue; }
        if (name == "aivoice.hubert") { ai.hubert = value; continue; }
        if (name == "aivoice.rmvpe")  { ai.rmvpe  = value; continue; }
        if (name == "aivoice.index")  { ai.index  = value; continue; }
        if (name == "aivoice.chunk")  { ai.chunkSec = value.getDoubleValue(); continue; }
        if (name == "aivoice.device") { ai.device = value == "gpu" ? 1 : value == "cpu" ? 2 : 0; continue; }
        if (name == "aivoice.realtime") { aiRealtime = value == "true"; continue; }
        if (name == "chain.order")    { setParam (chain.params, name, value); continue; }
        const var v = (value == "true" || value == "false") ? var (value == "true") : var (value.getDoubleValue());

        if (! setParam (chain.params, name, v))
        {
            std::cerr << "Unknown setting: " << name << std::endl;
            return 1;
        }
    }

    if (chain.params.denoiseQuality.load() == 1 && ! chain.loadHighQuality())
        std::cerr << "High quality noise removal is not available (clarus_df library missing), using the standard one" << std::endl;

    const int block = 480;
    chain.prepare (reader->sampleRate, block);

    if (ai.voice.isNotEmpty())
    {
        chain.aiVoice.report = [] (const var& e) { std::cerr << JSON::toString (e, true) << std::endl; };
        if (aiRealtime)
        {
            chain.aiVoice.load (ai);
            while (chain.aiVoice.getState() == clarus::AiVoice::State::loading)
                Thread::sleep (20);
            if (chain.aiVoice.getState() != clarus::AiVoice::State::ready)
                return 1;
        }
        else
        {
            chain.aiVoice.configure (ai);
            if (! chain.aiVoice.openOffline())
                return 1;
        }
    }
    const double started = Time::getMillisecondCounterHiRes();

    outFile.deleteFile();
    auto stream = outFile.createOutputStream();

    if (stream == nullptr)
    {
        std::cerr << "Cannot write " << outFile.getFullPathName() << std::endl;
        return 1;
    }

    WavAudioFormat wav;
    std::unique_ptr<AudioFormatWriter> writer (wav.createWriterFor (stream.get(), reader->sampleRate, 1, 24, {}, 0));

    if (writer == nullptr)
        return 1;

    stream.release();

    AudioBuffer<float> in ((int) reader->numChannels, block), mono (1, block);

    for (int64 pos = 0; pos < reader->lengthInSamples; pos += block)
    {
        const int n = (int) jmin ((int64) block, reader->lengthInSamples - pos);
        reader->read (&in, 0, n, pos, true, true);

        mono.clear();
        for (int ch = 0; ch < in.getNumChannels(); ++ch)
            mono.addFrom (0, 0, in, ch, 0, n, 1.0f / (float) in.getNumChannels());

        chain.process (mono.getWritePointer (0), n);
        writer->writeFromAudioSampleBuffer (mono, 0, n);

        if (aiRealtime)   // keep to the clock, like a sound card would
        {
            const double due = started + (double) (pos + n) * 1000.0 / reader->sampleRate;
            const double now = Time::getMillisecondCounterHiRes();
            if (due > now) Thread::sleep ((int) (due - now));
        }
    }

    writer.reset();
    if (ai.voice.isNotEmpty())
        std::cerr << "AI voice key at the end: " << chain.aiVoice.currentKey() << std::endl;
    if (aiRealtime)
        std::cerr << "AI voice: " << chain.aiVoice.readSlowChunks() << " slow chunks, ran dry "
                  << chain.aiVoice.readUnderruns() << " times" << std::endl;
    std::cout << "Wrote " << outFile.getFullPathName() << std::endl;
    return 0;
}

} // namespace

//==============================================================================
int main (int argc, char* argv[])
{
   #if JUCE_WINDOWS
    // If the engine ever crashes, end at once instead of hanging under Windows Error
    // Reporting: Clarus sees it exit and starts it again.
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
   #endif
   #if JUCE_LINUX
    // Signing out sends SIGTERM to every program at once. A thread below waits for it (all
    // threads started from here on leave it alone) and quits as usual, which puts the
    // default mic back.
    sigset_t endSignals;
    sigemptyset (&endSignals);
    for (int s : { SIGTERM, SIGINT, SIGHUP }) sigaddset (&endSignals, s);
   #endif
    const StringArray args (argv + 1, argc - 1);

    if (args.size() >= 3 && args[0] == "--process")
        return processFile (args);

    if (args.size() >= 2 && args[0] == "--roomcheck")
    {
        // testing: the room check on a sound file
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (File::getCurrentWorkingDirectory().getChildFile (args[1])));
        if (reader == nullptr) { std::cerr << "Cannot read " << args[1] << std::endl; return 1; }
        AudioBuffer<float> b ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&b, 0, (int) reader->lengthInSamples, 0, true, true);
        const auto r = clarus::RoomCheck::analyse (b.getReadPointer (0), (size_t) b.getNumSamples(), reader->sampleRate);
        auto e = makeEvent ("roomcheck.done");
        auto* o = e.getDynamicObject();
        o->setProperty ("ok", r.ok); o->setProperty ("littleEcho", r.littleEcho); o->setProperty ("amount", r.amount);
        o->setProperty ("voiceSeconds", r.voiceSeconds); o->setProperty ("overshootDry", r.overshootDry);
        o->setProperty ("overshootQuarter", r.overshootQuarter); o->setProperty ("message", r.message);
        emit (e);
        return 0;
    }

    if (args.contains ("--rename-cable") || args.contains ("--restore-cable"))
        return clarus::renameCableDevices (args.contains ("--restore-cable"));

   #if JUCE_LINUX
    pthread_sigmask (SIG_BLOCK, &endSignals, nullptr);
   #endif
    ScopedJuceInitialiser_GUI juceInit;
   #if JUCE_LINUX
    std::thread ([endSignals]
    {
        int which = 0;
        sigwait (&endSignals, &which);
        MessageManager::callAsync ([] { MessageManager::getInstance()->stopDispatchLoop(); });
    }).detach();
   #endif
    auto engineHolder = std::make_unique<Engine>();
    auto& engine = *engineHolder;

    if (args.contains ("--list-devices"))
    {
        emit (engine.describeDevices());
        return 0;
    }

    emit (makeEvent ("ready"));

    // Read commands on a background thread and hand each one to the message
    // thread. When stdin closes (the interface went away), shut down.
    std::thread reader ([&engine]
    {
        std::string line;

        while (std::getline (std::cin, line))
        {
            const auto parsed = JSON::parse (String::fromUTF8 (line.c_str()));

            if (! parsed.isObject())
                continue;

            MessageManager::callAsync ([&engine, parsed] { engine.handleCommand (parsed); });
        }

        MessageManager::callAsync ([] { MessageManager::getInstance()->stopDispatchLoop(); });
    });

    reader.detach();
    MessageManager::getInstance()->runDispatchLoop();
    engineHolder.reset();   // puts the default mic and every program's sound back

   #if JUCE_LINUX
    // A normal exit waits for stdin, which the reader thread holds until the app closes it
    std::_Exit (0);
   #endif
    return 0;
}
