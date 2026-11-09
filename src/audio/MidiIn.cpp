#include "audio/MidiIn.h"
#include "audio/Engine.h"
#include <alsa/asoundlib.h>
#include <poll.h>
#include <cstdio>
#include <vector>

namespace daw {

MidiIn& Midi()
{
    static MidiIn m;
    return m;
}

MidiIn::~MidiIn() { Stop(); }

bool MidiIn::Start()
{
    if (seq_) return true;
    if (snd_seq_open(&seq_, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0) {
        std::fprintf(stderr, "midi: cannot open ALSA sequencer\n");
        seq_ = nullptr;
        return false;
    }
    snd_seq_set_client_name(seq_, "DS-DAW2");
    self_ = snd_seq_client_id(seq_);
    port_ = snd_seq_create_simple_port(seq_, "in", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                       SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (port_ < 0) { snd_seq_close(seq_); seq_ = nullptr; return false; }
    // hot-plug notifications
    snd_seq_connect_from(seq_, port_, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
    connectAll();
    running_ = true;
    thread_ = std::thread([this] { run(); });
    return true;
}

void MidiIn::Stop()
{
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (seq_) { snd_seq_close(seq_); seq_ = nullptr; }
}

void MidiIn::connectFrom(int client, int port)
{
    if (client == self_ || client == SND_SEQ_CLIENT_SYSTEM) return;
    snd_seq_port_info_t* pi;
    snd_seq_port_info_alloca(&pi);
    if (snd_seq_get_any_port_info(seq_, client, port, pi) < 0) return;
    const unsigned caps = snd_seq_port_info_get_capability(pi);
    const unsigned need = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
    if ((caps & need) != need || (caps & SND_SEQ_PORT_CAP_NO_EXPORT)) return;
    if (!(snd_seq_port_info_get_type(pi) & (SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_HARDWARE | SND_SEQ_PORT_TYPE_SOFTWARE | SND_SEQ_PORT_TYPE_APPLICATION))) return;
    if (snd_seq_connect_from(seq_, port_, client, port) == 0) {
        connections_.fetch_add(1);
        std::printf("midi: connected %d:%d %s\n", client, port, snd_seq_port_info_get_name(pi));
    }
}

void MidiIn::connectAll()
{
    snd_seq_client_info_t* ci;
    snd_seq_port_info_t* pi;
    snd_seq_client_info_alloca(&ci);
    snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    while (snd_seq_query_next_client(seq_, ci) >= 0) {
        const int client = snd_seq_client_info_get_client(ci);
        snd_seq_port_info_set_client(pi, client);
        snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(seq_, pi) >= 0) connectFrom(client, snd_seq_port_info_get_port(pi));
    }
}

void MidiIn::run()
{
    const int nfds = snd_seq_poll_descriptors_count(seq_, POLLIN);
    std::vector<pollfd> fds(size_t(std::max(nfds, 1)));
    snd_seq_poll_descriptors(seq_, fds.data(), unsigned(fds.size()), POLLIN);
    Engine& eng = Audio();

    while (running_) {
        if (poll(fds.data(), nfds_t(fds.size()), 100) <= 0) continue;
        snd_seq_event_t* ev = nullptr;
        while (snd_seq_event_input(seq_, &ev) >= 0 && ev) {
            const int src = ev->data.note.channel & 15;
            const int ch = route.load() == Route::Follow ? selectedChannel.load() : src;
            switch (ev->type) {
            case SND_SEQ_EVENT_NOTEON:
                eng.NoteOn(ch, ev->data.note.note, ev->data.note.velocity);
                break;
            case SND_SEQ_EVENT_NOTEOFF:
                eng.NoteOff(ch, ev->data.note.note);
                break;
            case SND_SEQ_EVENT_CONTROLLER:
                if (ev->data.control.param == 0) bankMsb_[ch] = ev->data.control.value;
                else eng.Controller(ch, int(ev->data.control.param), ev->data.control.value);
                break;
            case SND_SEQ_EVENT_PGMCHANGE: {
                int bank = bankMsb_[ch];
                if (ch == kDrumChannel && bank == 0) bank = 128; // GM drums
                eng.SetProgram(ch, bank, ev->data.control.value);
                break;
            }
            case SND_SEQ_EVENT_PITCHBEND:
                eng.PitchBend(ch, ev->data.control.value + 8192);
                break;
            case SND_SEQ_EVENT_PORT_START:
                connectFrom(ev->data.addr.client, ev->data.addr.port);
                continue;
            default:
                continue;
            }
            events_.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

} // namespace daw
