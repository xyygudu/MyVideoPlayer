#include "graph/port.h"

#include <spdlog/spdlog.h>

namespace mvp::graph {

// --- InputPort ---

std::optional<MediaBuffer> InputPort::Pull() {
    if (!link_) {
        return std::nullopt;
    }
    while (auto buf = link_->Pop()) {
        if (Usable(*buf)) {
            return buf;
        }
    }
    return std::nullopt;
}

std::optional<MediaBuffer> InputPort::TryPull() {
    if (!link_) {
        return std::nullopt;
    }
    while (auto buf = link_->TryPop()) {
        if (Usable(*buf)) {
            return buf;
        }
    }
    return std::nullopt;
}

bool InputPort::BindReadySignal(const std::shared_ptr<LinkReadySignal>& signal) {
    if (!link_) return false;
    link_->BindReadySignal(signal);
    return true;
}

bool InputPort::Usable(const MediaBuffer& buf) const {
    const int epoch = CurrentEpoch();
    if (buf.serial() != epoch) {
        SPDLOG_DEBUG("InputPort[{}]: drop stale buffer serial={} epoch={}", owner_->Name(),
                     buf.serial(), epoch);
        return false;
    }
    if (!buf.IsValid()) {
        SPDLOG_WARN("InputPort[{}]: drop malformed buffer", owner_->Name());
        return false;
    }
    return true;
}

// --- OutputPort ---

bool OutputPort::Connect(InputPort* peer, LinkCapacity capacity) {
    if (!peer) {
        SPDLOG_ERROR("OutputPort::Connect: peer is null");
        return false;
    }

    peer_ = peer;
    peer->peer_ = this;

    // Create a Link only if the downstream node is Active.
    // Passive downstream nodes are called synchronously via Process().
    if (peer->Owner()->Threading() == ThreadingMode::kActive) {
        link_ = std::make_unique<Link>(capacity);
        peer->link_ = link_.get();
    }

    return true;
}

bool OutputPort::Push(MediaBuffer buf) {
    if (!peer_) {
        return true;
    }

    INode* downstream = peer_->Owner();

    if (downstream->Threading() == ThreadingMode::kActive) {
        // Asynchronous: enqueue into the Link.
        return !link_ || link_->Push(std::move(buf));
    }

    // Synchronous call: Process on current thread.
    // The emit callback stamps each output with the input's seek epoch
    // and routes it to the Passive node's own output ports.
    const int serial = buf.serial();
    bool delivered = true;
    downstream->Process(std::move(buf), [downstream, serial, &delivered](MediaBuffer out) {
        out.set_serial(serial);
        auto outputs = downstream->Outputs();
        if (!outputs.empty() && !outputs[0]->Push(std::move(out))) {
            delivered = false;
        }
    });
    return delivered;
}

void OutputPort::FlushLink() {
    if (link_) {
        link_->Flush();
    }
}

void OutputPort::AbortLink() {
    if (link_) {
        link_->Abort();
    }
}

void RelayVideoFrameCaps(InputPort& input, OutputPort& output) {
    const FormatCaps base = FormatCaps::VideoFrames();
    output.SetCaps(base);
    const auto relayed =
        output.IsConnected() ? FormatCaps::Intersect(base, output.Peer()->Caps()) : std::nullopt;
    input.SetCaps(relayed.value_or(base));
}

}  // namespace mvp::graph
