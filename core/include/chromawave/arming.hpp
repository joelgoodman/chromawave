#pragma once
// Device activation. See docs/EXPRESSION-MODEL.md §4.
//
// A controller may be present on the bus and still emit nothing. Activation is a
// state machine, not an assumption. Only ROLI devices need a keepalive today; the
// same machinery covers "user must select a mode" by exposing NeedsUserAction.

#include <chrono>
#include <cstdint>
#include <vector>

#include "canonical.hpp"
#include "sysex.hpp"

namespace chromawave {

enum class ArmState { Idle, Arming, Ready, Stalled };

class Arming {
public:
    explicit Arming(const DeviceProfile& p, uint64_t nowMicros = 0)
        : profile_(p), lastEmit_(nowMicros) {
        // A USER_SELECT_MODE device stays Idle until its own traffic proves the user
        // picked the mode (EXPRESSION-MODEL §0.4/§4, docs/devices/orchid.md); only
        // notifyActivity() moves it on. Starting it Ready made needsUserAction() dead.
        switch (p.caps.activation) {
        case Activation::SendKeepalive: state_ = ArmState::Arming; break;
        case Activation::UserSelectMode: state_ = ArmState::Idle; break;
        default: state_ = ArmState::Ready; break;
        }
    }

    ArmState state() const { return state_; }
    /// True while a USER_SELECT_MODE device has produced no traffic: the user must
    /// select the device's MIDI mode; the host cannot do it.
    bool needsUserAction() const {
        return profile_.caps.activation == Activation::UserSelectMode &&
               state_ == ArmState::Idle;
    }

    /// Call when the device produced any traffic; proves it is awake.
    void notifyActivity(uint64_t nowMicros) {
        lastActivity_ = nowMicros;
        if (state_ != ArmState::Ready) state_ = ArmState::Ready;
    }

    /// Emit whatever is due. Returns packets to send (may be empty).
    std::vector<std::vector<uint8_t>> poll(uint64_t nowMicros) {
        std::vector<std::vector<uint8_t>> out;
        if (profile_.caps.activation != Activation::SendKeepalive) return out;

        const uint64_t periodUs = uint64_t(profile_.keepalivePeriodMs) * 1000ull;
        if (!sentTopology_) {
            out.push_back(sysex::deviceCommand(sysex::HostCommand::RequestTopology, 0x00));
            sentTopology_ = true;
            lastEmit_ = nowMicros;
            return out;
        }
        if (nowMicros - lastEmit_ >= periodUs) {
            out.push_back(sysex::deviceCommand(sysex::HostCommand::EndApiMode, 0x7D));
            lastEmit_ = nowMicros;
        }
        // No traffic for 3 s while claiming to be arming => stalled.
        if (state_ == ArmState::Ready && nowMicros - lastActivity_ > 3'000'000ull)
            state_ = ArmState::Stalled;
        return out;
    }

private:
    DeviceProfile profile_;
    ArmState state_ = ArmState::Idle;
    uint64_t lastEmit_ = 0;
    uint64_t lastActivity_ = 0;
    bool sentTopology_ = false;
};

} // namespace chromawave
