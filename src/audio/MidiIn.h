#pragma once
// ALSA sequencer MIDI input. Creates the port "DS-DAW2:in", connects every readable
// MIDI port (also ones plugged in later) and forwards events to the Engine.
#include "audio/Engine.h"
#include <atomic>
#include <string>
#include <thread>

struct _snd_seq;

namespace daw {

class MidiIn {
public:
    enum class Route { Follow, Multi };

    ~MidiIn();
    bool Start();
    void Stop();

    // Follow: everything plays the selected channel (typical single keyboard).
    // Multi:  MIDI channel N plays rack channel N.
    std::atomic<Route> route{Route::Follow};
    std::atomic<int> selectedChannel{0};

    bool Ok() const { return seq_ != nullptr; }
    unsigned EventCounter() const { return events_.load(std::memory_order_relaxed); }
    int Connections() const { return connections_.load(std::memory_order_relaxed); }

private:
    void run();
    void connectAll();
    void connectFrom(int client, int port);

    ::_snd_seq* seq_ = nullptr;
    int port_ = -1;
    int self_ = -1;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<unsigned> events_{0};
    std::atomic<int> connections_{0};
    int bankMsb_[kChannels] = {};
};

MidiIn& Midi();

} // namespace daw
