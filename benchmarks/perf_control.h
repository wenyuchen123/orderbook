#pragma once

// Switches perf's counters on and off around the timed region.
// Does nothing unless scripts/perf.sh provides the two FIFOs.

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <stdexcept>

class PerfControl
{
public:
    static void Enable() { Instance().Send("enable\n"); }
    static void Disable() { Instance().Send("disable\n"); }

private:
    PerfControl()
    {
        const char *control = std::getenv("PERF_CTL_FIFO");
        const char *ack = std::getenv("PERF_ACK_FIFO");
        if (!control || !ack)
            return;
        control_ = open(control, O_WRONLY);
        ack_ = open(ack, O_RDONLY);
        if (control_ < 0 || ack_ < 0)
            throw std::runtime_error("Cannot open the perf FIFOs");
    }

    static PerfControl &Instance()
    {
        static PerfControl instance;
        return instance;
    }

    // Waits for perf's answer, so counting has really started or stopped on return.
    void Send(const char *command)
    {
        if (control_ < 0)
            return;
        char reply[16];
        const auto length = static_cast<ssize_t>(std::strlen(command));
        if (write(control_, command, std::strlen(command)) != length || read(ack_, reply, sizeof reply) < 3 ||
            std::strncmp(reply, "ack", 3) != 0)
            throw std::runtime_error("perf did not acknowledge a command");
    }

    int control_ = -1;
    int ack_ = -1;
};
