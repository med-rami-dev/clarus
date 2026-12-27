// Clarus engine - phone mic
//
// Lets the Clarus Mic app on an Android phone be the microphone. The phone
// records its own mic and sends the sound to the PC; the engine then runs it
// through the same cleanup chain and virtual mic as a mic plugged into the PC.
//
// Two ways in, one protocol:
//   Wi-Fi  the phone finds the PC with a UDP broadcast on port 47810 (or the
//          user types the PC's address), then connects over TCP to port 47811.
//   USB    the Clarus window runs "adb reverse tcp:47811 tcp:47811", so the
//          phone connects to 127.0.0.1:47811 on itself and adb carries the
//          connection over the cable. The PC sees it arrive from 127.0.0.1.
//
// Protocol (TCP):
//   phone -> PC   one JSON line: {"clarus":1,"name":"Pixel 7","code":"4821","rate":48000,"formats":["f32","s16"]}
//   PC -> phone   one JSON line: {"ok":true,"pc":"DESKTOP-1","format":"f32"} or {"ok":false,"reason":"code"}
//   phone -> PC   then raw mono samples at "rate", until it disconnects: 32-bit
//                 little-endian floats when the reply says "format":"f32", otherwise
//                 16-bit little-endian integers.
// "formats" is new in Clarus 1.5.21 and Clarus Mic 1.3. A phone app that leaves it
// out gets no "format" in the reply and sends 16-bit, as before; a newer phone app
// that gets no "format" back (an older Clarus) sends 16-bit too.
// Over Wi-Fi the phone must send the pairing code shown in the Clarus window,
// so nobody else on the network can talk into your mic. Over USB (127.0.0.1)
// no code is needed: only a phone this PC has allowed with adb can get there.
//
// Discovery (UDP 47810):
//   phone -> broadcast   {"clarus":"discover","v":1}
//   PC -> phone          {"clarus":"here","v":1,"name":"DESKTOP-1","port":47811}
//
// Getting the app (HTTP 47812): while the phone mic is on, http://<PC address>:47812/
// in the phone's browser offers the Clarus Mic APK that comes with Clarus. This
// is the only file served. All three ports belong to the engine, so Windows asks
// once whether Clarus may use the network.

#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <list>
#include <thread>
#include <memory>
#include <mutex>
#include <vector>

namespace clarus
{

//==============================================================================
/** Holds the phone's sound between the network thread and the audio thread.

    The phone records on its own clock, usually at 48 kHz, and the PC plays on
    another one, maybe at 44.1 kHz. The buffer converts the rate and reads a
    hair faster or slower (at most 0.3%) to keep the waiting sound near its
    target. Wi-Fi delivers in bursts, so the target grows a little each time the
    sound runs dry and slowly shrinks again while it doesn't. Works on any
    system, so it can be tested away from Windows. */
class PhoneBuffer
{
public:
    PhoneBuffer() : fifo (capacity), data ((size_t) capacity, 0.0f),
                    in ((size_t) maxBlock * 2 + 64, 0.0f), out ((size_t) maxBlock, 0.0f) {}

    //==========================================================================
    // Network thread

    /** A phone connected: throw away anything left from before. */
    void start (double phoneRate, bool overUsb) noexcept
    {
        inRate.store (phoneRate);
        baseTargetMs.store (overUsb ? 30.0 : 50.0);
        generation.fetch_add (1);
        live.store (true);
    }

    void stop() noexcept   { live.store (false); generation.fetch_add (1); }

    /** Samples from 32-bit float phones. Anything that is not a finite number becomes silence. */
    void write (const float* samples, int count) noexcept
    {
        auto clean = [] (float v) { return std::isfinite (v) ? juce::jlimit (-4.0f, 4.0f, v) : 0.0f; };
        int s1, n1, s2, n2;
        fifo.prepareToWrite (count, s1, n1, s2, n2);
        for (int i = 0; i < n1; ++i) data[(size_t) (s1 + i)] = clean (samples[i]);
        for (int i = 0; i < n2; ++i) data[(size_t) (s2 + i)] = clean (samples[n1 + i]);
        fifo.finishedWrite (n1 + n2);
    }

    void write (const int16_t* samples, int count) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (count, s1, n1, s2, n2);   // when full the rest is dropped
        for (int i = 0; i < n1; ++i) data[(size_t) (s1 + i)] = samples[i] * (1.0f / 32768.0f);
        for (int i = 0; i < n2; ++i) data[(size_t) (s2 + i)] = samples[n1 + i] * (1.0f / 32768.0f);
        fifo.finishedWrite (n1 + n2);
    }

    //==========================================================================
    // Audio thread (prepare is called before the audio starts)

    void prepare (double deviceRate) noexcept
    {
        outRate = deviceRate;
        seenGeneration = -1;
    }

    /** Fills `numSamples` of mono sound; silence where the phone has sent nothing. */
    void read (float* dst, int numSamples) noexcept
    {
        juce::FloatVectorOperations::clear (dst, numSamples);

        const int gen = generation.load();
        if (gen != seenGeneration)
        {
            seenGeneration = gen;
            discard (fifo.getNumReady());
            primed = false;
            targetMs = baseTargetMs.load();
            quietSeconds = 0.0;
            trim = 0.0;
        }

        if (! live.load())
            return;

        for (int done = 0; done < numSamples; done += maxBlock)
            readChunk (dst + done, juce::jmin (maxBlock, numSamples - done));
    }

    /** How long the sound waits in the buffer right now, in milliseconds. */
    int delayMs() const noexcept      { return (int) (fifo.getNumReady() * 1000.0 / juce::jmax (1.0, inRate.load())); }

    /** How many times the sound ran dry since the last call. */
    int takeDropouts() noexcept       { return dropouts.exchange (0); }

private:
    void readChunk (float* dst, int numSamples) noexcept
    {
        const double rateIn = inRate.load();
        const double perMs = rateIn / 1000.0;
        int ready = fifo.getNumReady();

        // Wait for the cushion before playing, so uneven delivery does not crackle
        if (! primed)
        {
            if (ready < (int) (targetMs * perMs))
                return;
            primed = true;
            averageFill = ready;
            interp.reset();
            // The resampler holds back its first 100 samples; start fading in once
            // real sound comes out of it, not before
            fade = -juce::WindowedSincInterpolator::getBaseLatency() / 240.0f;
        }

        // After a stall (Wi-Fi hiccup, PC busy) the phone's sound arrives in one
        // burst. Catching up at 0.3% would take minutes, so skip ahead once
        // when far more than the cushion waits.
        if (ready > (int) ((targetMs + 200.0) * perMs))
        {
            discard (ready - (int) (targetMs * perMs));
            ready = fifo.getNumReady();
            averageFill = ready;
        }

        const double seconds = numSamples / outRate;
        const double target = targetMs * perMs;
        averageFill += (ready - averageFill) * juce::jmin (1.0, seconds / 1.0);
        const double error = (averageFill - target) / target;
        trim = juce::jlimit (-0.002, 0.002, trim + error * 0.0001 * seconds);
        const double speed = (rateIn / outRate) * (1.0 + juce::jlimit (-0.003, 0.003, trim + error * 0.001));

        // Shrink the cushion again after a quiet spell without dropouts
        quietSeconds += seconds;
        if (quietSeconds > 20.0 && targetMs > baseTargetMs.load())
        {
            targetMs = juce::jmax (baseTargetMs.load(), targetMs - 10.0);
            quietSeconds = 0.0;
        }

        int produce = numSamples;
        int need = (int) std::ceil (produce * speed) + 4;
        bool ranDry = false;

        if (need > ready)
        {
            ranDry = true;
            // Ran dry: play what is there, then build a bigger cushion
            primed = false;
            targetMs = juce::jmin (250.0, targetMs + 30.0);
            quietSeconds = 0.0;
            dropouts.fetch_add (1);
            produce = juce::jmax (0, (int) ((ready - 4) / speed));
            need = ready;
        }

        if (produce <= 0)
            return;

        int s1, n1, s2, n2;
        fifo.prepareToRead (need, s1, n1, s2, n2);
        std::copy_n (data.begin() + s1, n1, in.begin());
        std::copy_n (data.begin() + s2, n2, in.begin() + n1);

        const int used = interp.process (speed, in.data(), out.data(), produce, n1 + n2, 0);
        fifo.finishedRead (juce::jmin (used, n1 + n2));

        // A short fade in after each restart, so it starts without a click
        for (int i = 0; i < produce; ++i)
        {
            fade = juce::jmin (1.0f, fade + 1.0f / 240.0f);
            dst[i] = out[(size_t) i] * juce::jmax (0.0f, fade);
        }

        // And a short fade out when the sound runs dry, so a Wi-Fi gap does not click
        if (ranDry)
        {
            const int tail = juce::jmin (produce, 240);
            for (int i = 0; i < tail; ++i)
                dst[produce - tail + i] *= (float) (tail - 1 - i) / (float) tail;
        }
    }

    void discard (int count) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (count, s1, n1, s2, n2);
        fifo.finishedRead (n1 + n2);
        interp.reset();
    }

    static constexpr int capacity = 96000;   // two seconds at 48 kHz
    static constexpr int maxBlock = 4096;

    juce::AbstractFifo fifo;
    std::vector<float> data;
    std::atomic<double> inRate { 48000.0 }, baseTargetMs { 50.0 };
    std::atomic<int> generation { 0 }, dropouts { 0 };
    std::atomic<bool> live { false };

    // Audio thread only
    double outRate = 48000.0;
    int seenGeneration = -1;
    bool primed = false;
    double averageFill = 0.0, trim = 0.0, targetMs = 50.0, quietSeconds = 0.0;
    float fade = 0.0f;
    // Windowed sinc keeps the phone's sound flat up to 20 kHz while it follows the
    // two clocks; the Lagrange one used before 1.5.21 dulled the top by 1 to 8 dB.
    juce::WindowedSincInterpolator interp;
    std::vector<float> in, out;
};

//==============================================================================
/** What the Clarus window shows about the phone. */
struct PhoneState
{
    bool enabled = false, listening = false, connected = false;
    juce::String error;             // "port" when another program has the port
    juce::String device, via, address;
    int rate = 0;
    juce::String format;            // "f32" or "s16", how the phone sends its samples
    juce::String refusedDevice, refusedReason;   // the last phone turned away, and why

    bool operator== (const PhoneState& o) const
    {
        return enabled == o.enabled && listening == o.listening && connected == o.connected && error == o.error
            && device == o.device && via == o.via && address == o.address && rate == o.rate && format == o.format
            && refusedDevice == o.refusedDevice && refusedReason == o.refusedReason;
    }
    bool operator!= (const PhoneState& o) const { return ! (*this == o); }
};

//==============================================================================
/** Waits for the phone app, checks its pairing code and feeds its sound into a PhoneBuffer. */
class PhoneMicServer final : private juce::Thread
{
public:
    static constexpr int defaultPort = 47811;
    static constexpr int discoveryPort = 47810;
    static constexpr int downloadPort = 47812;

    explicit PhoneMicServer (PhoneBuffer& target) : juce::Thread ("Clarus phone mic"), buffer (target) {}
    ~PhoneMicServer() override { setEnabled (false, defaultPort, {}); }

    /** Called (on the network thread or the caller's) whenever the state changes. */
    std::function<void (const PhoneState&)> onChange;

    /** Opens or closes the ports. The code is the four digits shown in the window.
        `appFile` is the Clarus Mic APK offered on the download port (may not exist). */
    void setEnabled (bool shouldListen, int port, const juce::String& pairingCode, const juce::File& appFile = {})
    {
        {
            const std::lock_guard<std::mutex> lock (settingsLock);
            code = pairingCode.trim();
            apk = appFile;
        }

        const bool restart = shouldListen && (! isThreadRunning() || port != tcpPort.load());

        if (! shouldListen || restart)
        {
            signalThreadShouldExit();
            stopThread (3000);
            buffer.stop();
        }

        tcpPort = port;
        updateState ([&] (PhoneState& s) { s.enabled = shouldListen; if (! shouldListen) { s.listening = s.connected = false; s.error = {}; } });

        if (restart)
            startThread();
    }

    PhoneState getState() const
    {
        const std::lock_guard<std::mutex> lock (stateLock);
        return state;
    }

    /** This PC's addresses on the local network, for the phone to type in. */
    static juce::StringArray localAddresses()
    {
        juce::StringArray result;
        for (auto& ip : juce::IPAddress::getAllAddresses (false))
        {
            const auto text = ip.toString();
            if (! text.startsWith ("127.") && ! text.startsWith ("169.254.") && text != "0.0.0.0")
                result.addIfNotAlreadyThere (text);
        }
        return result;
    }

private:
    void run() override
    {
        juce::StreamingSocket listener;
        juce::DatagramSocket discovery (true);

        if (! listener.createListener (tcpPort))
        {
            updateState ([] (PhoneState& s) { s.listening = false; s.error = "port"; });
            return;
        }

        discovery.bindToPort (discoveryPort);   // discovery is a nicety: typing the address still works without it
        juce::StreamingSocket download;
        download.createListener (downloadPort); // so is the download page
        updateState ([] (PhoneState& s) { s.listening = true; s.error = {}; });

        std::unique_ptr<juce::StreamingSocket> client;
        std::vector<char> bytes (8192);
        int bytesPerSample = 2;            // 4 for phones that send 32-bit floats
        juce::uint32 lastData = 0;

        while (! threadShouldExit())
        {
            if (client != nullptr)
            {
                const int ready = client->waitUntilReady (true, 10);
                if (ready > 0)
                {
                    const int got = client->read (bytes.data(), (int) bytes.size(), false);
                    if (got <= 0)
                    {
                        dropClient (client);
                        continue;
                    }
                    lastData = juce::Time::getMillisecondCounter();
                    feed (bytes.data(), got, bytesPerSample);
                }
                else if (ready < 0 || juce::Time::getMillisecondCounter() - lastData > 4000)
                {
                    dropClient (client);   // gone, or silent for four seconds (phone asleep, Wi-Fi lost)
                    continue;
                }
            }

            answerDiscovery (discovery, client == nullptr ? 40 : 0);

            if (download.isConnected() && download.waitUntilReady (true, 0) > 0)
                if (auto* visitor = download.waitForNextConnection())
                    serveDownload (std::unique_ptr<juce::StreamingSocket> (visitor));

            if (listener.waitUntilReady (true, client == nullptr ? 40 : 0) > 0)
            {
                std::unique_ptr<juce::StreamingSocket> incoming (listener.waitForNextConnection());
                if (incoming != nullptr && greet (*incoming, bytesPerSample))
                {
                    // A newer connection wins: usually the same phone coming back after a drop
                    if (client != nullptr)
                        client->close();
                    client = std::move (incoming);
                    carryCount = 0;
                    lastData = juce::Time::getMillisecondCounter();
                }
            }
        }

        if (client != nullptr)
            dropClient (client);
        listener.close();
        discovery.shutdown();
        download.close();
        for (auto& d : downloads)
        {
            d.socket->close();   // ends a download that is still going
            d.worker.join();
        }
        downloads.clear();
        updateState ([] (PhoneState& s) { s.listening = false; s.connected = false; });
    }

    /** Reads the phone's hello line and answers it. True when the phone may stream. */
    bool greet (juce::StreamingSocket& socket, int& bytesPerSample)
    {
        juce::String line;
        const auto started = juce::Time::getMillisecondCounter();
        char c = 0;

        while (line.length() < 1024 && juce::Time::getMillisecondCounter() - started < 3000)
        {
            if (socket.waitUntilReady (true, 100) <= 0)
                continue;
            if (socket.read (&c, 1, false) <= 0)
                return false;
            if (c == '\n')
                break;
            line += c;
        }

        const auto hello = juce::JSON::parse (line);
        if (! hello.isObject() || (int) hello["clarus"] != 1)
            return false;

        const auto name = hello["name"].toString().substring (0, 60).trim();
        const auto address = socket.getHostName();
        const bool usb = address.startsWith ("127.") || address == "::1";   // adb reverse arrives from this PC itself
        const int rate = (int) hello["rate"];

        bool floats = false;
        if (auto* formats = hello["formats"].getArray())
            for (auto& f : *formats)
                floats = floats || f.toString() == "f32";

        juce::String expected;
        {
            const std::lock_guard<std::mutex> lock (settingsLock);
            expected = code;
        }

        juce::String reason;
        if (rate != 48000 && rate != 44100 && rate != 32000 && rate != 24000 && rate != 16000)
            reason = "rate";
        else if (! usb && (expected.isEmpty() || hello["code"].toString().trim() != expected))
            reason = "code";

        auto* reply = new juce::DynamicObject();
        reply->setProperty ("ok", reason.isEmpty());
        if (reason.isNotEmpty()) reply->setProperty ("reason", reason);
        reply->setProperty ("pc", juce::SystemStats::getComputerName());
        if (reason.isEmpty() && floats) reply->setProperty ("format", "f32");
        const auto text = juce::JSON::toString (juce::var (reply), true) + "\n";
        socket.write (text.toRawUTF8(), (int) text.getNumBytesAsUTF8());

        if (reason.isNotEmpty())
        {
            updateState ([&] (PhoneState& s) { s.refusedDevice = name; s.refusedReason = reason; });
            socket.close();
            return false;
        }

        bytesPerSample = floats ? 4 : 2;
        buffer.start (rate, usb);
        updateState ([&] (PhoneState& s)
        {
            s.connected = true;
            s.device = name.isNotEmpty() ? name : juce::String ("Phone");
            s.via = usb ? "usb" : "wifi";
            s.address = usb ? juce::String() : address;
            s.rate = rate;
            s.format = floats ? "f32" : "s16";
            s.refusedDevice = {};
            s.refusedReason = {};
        });
        return true;
    }

    void answerDiscovery (juce::DatagramSocket& socket, int timeoutMs)
    {
        if (socket.getBoundPort() < 0 || socket.waitUntilReady (true, timeoutMs) <= 0)
            return;

        char packet[512];
        juce::String sender;
        int senderPort = 0;
        const int got = socket.read (packet, (int) sizeof (packet) - 1, false, sender, senderPort);
        if (got <= 0)
            return;

        packet[got] = 0;
        const auto ask = juce::JSON::parse (juce::String::fromUTF8 (packet, got));
        if (! ask.isObject() || ask["clarus"].toString() != "discover")
            return;

        auto* reply = new juce::DynamicObject();
        reply->setProperty ("clarus", "here");
        reply->setProperty ("v", 1);
        reply->setProperty ("name", juce::SystemStats::getComputerName());
        reply->setProperty ("port", tcpPort.load());
        const auto text = juce::JSON::toString (juce::var (reply), true);
        socket.write (sender, senderPort, text.toRawUTF8(), (int) text.getNumBytesAsUTF8());
    }

    struct Download { std::shared_ptr<juce::StreamingSocket> socket; std::thread worker; std::shared_ptr<std::atomic<bool>> done; };

    /** Answers one browser request on its own thread, so the phone's sound keeps flowing. */
    void serveDownload (std::unique_ptr<juce::StreamingSocket> visitor)
    {
        // Forget finished downloads; allow a few at once
        for (auto it = downloads.begin(); it != downloads.end();)
        {
            if (it->done->load()) { it->worker.join(); it = downloads.erase (it); }
            else ++it;
        }
        if (downloads.size() >= 4)
            return;

        juce::File file;
        {
            const std::lock_guard<std::mutex> lock (settingsLock);
            file = apk;
        }

        Download d;
        d.socket = std::shared_ptr<juce::StreamingSocket> (visitor.release());
        d.done = std::make_shared<std::atomic<bool>> (false);
        d.worker = std::thread ([socket = d.socket, done = d.done, file]
        {
            answerBrowser (*socket, file);
            socket->close();
            done->store (true);
        });
        downloads.push_back (std::move (d));
    }

    static void answerBrowser (juce::StreamingSocket& socket, const juce::File& file)
    {
        juce::String request;
        const auto started = juce::Time::getMillisecondCounter();
        char c = 0;
        while (request.length() < 4096 && ! request.endsWith ("\r\n\r\n") && juce::Time::getMillisecondCounter() - started < 3000)
        {
            if (socket.waitUntilReady (true, 100) <= 0) continue;
            if (socket.read (&c, 1, false) <= 0) return;
            request += c;
        }

        const auto firstLine = request.upToFirstOccurrenceOf ("\r\n", false, false);
        const auto path = firstLine.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false);
        const bool head = firstLine.startsWith ("HEAD ");
        const bool get = head || firstLine.startsWith ("GET ");
        const bool haveApp = file.existsAsFile();

        auto send = [&socket] (const juce::String& text) { socket.write (text.toRawUTF8(), (int) text.getNumBytesAsUTF8()); };

        if (get && path == "/clarus-mic.apk" && haveApp)
        {
            send ("HTTP/1.1 200 OK\r\nContent-Type: application/vnd.android.package-archive\r\n"
                  "Content-Disposition: attachment; filename=\"clarus-mic.apk\"\r\n"
                  "Content-Length: " + juce::String (file.getSize()) + "\r\nConnection: close\r\n\r\n");
            if (head) return;
            juce::FileInputStream in (file);
            char chunk[16384];
            while (! in.isExhausted())
            {
                const int got = in.read (chunk, (int) sizeof (chunk));
                if (got <= 0 || socket.write (chunk, got) != got)
                    return;
            }
            return;
        }

        if (get && (path == "/" || path == "/index.html"))
        {
            const juce::String body = juce::String ("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>Clarus Mic</title>"
                "<style>body{font-family:sans-serif;background:#0b0b0c;color:#eee;margin:0;padding:32px 24px;line-height:1.5}"
                "h1{font-size:26px;margin:0 0 8px}p{color:#aaa}a.b{display:block;text-align:center;background:#f7782f;color:#111;"
                "font-weight:600;padding:16px;border-radius:12px;text-decoration:none;margin:24px 0}small{color:#777}</style></head><body>"
                "<h1>Clarus Mic</h1><p>Use this phone as the microphone of your PC, cleaned by Clarus.</p>")
                + (haveApp ? "<a class=\"b\" href=\"/clarus-mic.apk\">Download Clarus Mic</a>"
                             "<p>Then open the downloaded file and allow installing apps from your browser if Android asks. "
                             "Your browser may warn about the download because it comes from your own PC, not a store: choose Download anyway.</p>"
                           : "<p>The app file is not included in this copy of Clarus.</p>")
                + "<small>Android 6 or newer. Crafted by Mohamed Rami.</small></body></html>";
            send ("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: "
                  + juce::String ((int) body.getNumBytesAsUTF8()) + "\r\nConnection: close\r\n\r\n");
            if (! head) send (body);
            return;
        }

        send ("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    }

    /** Turns the incoming bytes into samples. A read can end partway through a sample,
        so up to three bytes wait in `carry` for the next read. */
    void feed (const char* bytes, int count, int bytesPerSample)
    {
        constexpr int maxSamples = 4200;
        int16_t ints[maxSamples];
        float floats[maxSamples];
        int n = 0;

        auto flush = [&]
        {
            if (n == 0) return;
            if (bytesPerSample == 4) buffer.write (floats, n);
            else                     buffer.write (ints, n);
            n = 0;
        };

        auto take = [&] (const uint8_t* b)
        {
            if (bytesPerSample == 4)
            {
                const uint32_t bits = (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24);
                float v;
                std::memcpy (&v, &bits, sizeof (v));
                floats[n++] = v;
            }
            else
            {
                ints[n++] = (int16_t) ((uint16_t) b[0] | ((uint16_t) b[1] << 8));
            }
            if (n == maxSamples) flush();
        };

        const auto* in = reinterpret_cast<const uint8_t*> (bytes);
        int i = 0;

        while (carryCount > 0 && i < count)
        {
            carry[(size_t) carryCount++] = in[i++];
            if (carryCount == bytesPerSample)
            {
                take (carry.data());
                carryCount = 0;
            }
        }

        for (; i + bytesPerSample <= count; i += bytesPerSample)
            take (in + i);

        while (i < count)
            carry[(size_t) carryCount++] = in[i++];

        flush();
    }

    void dropClient (std::unique_ptr<juce::StreamingSocket>& client)
    {
        client->close();
        client.reset();
        buffer.stop();
        updateState ([] (PhoneState& s) { s.connected = false; s.device = {}; s.via = {}; s.address = {}; s.rate = 0; s.format = {}; });
    }

    template <typename Fn>
    void updateState (Fn&& change)
    {
        PhoneState copy;
        bool changed = false;
        {
            const std::lock_guard<std::mutex> lock (stateLock);
            const PhoneState before = state;
            change (state);
            changed = state != before;
            copy = state;
        }
        if (changed && onChange)
            onChange (copy);
    }

    PhoneBuffer& buffer;
    std::array<uint8_t, 4> carry {};   // network thread only
    int carryCount = 0;
    std::atomic<int> tcpPort { defaultPort };
    std::mutex settingsLock;
    juce::String code;
    juce::File apk;
    std::list<Download> downloads;   // network thread only
    mutable std::mutex stateLock;
    PhoneState state;
};

} // namespace clarus
