#ifndef MVP_GRAPH_PORT_H_
#define MVP_GRAPH_PORT_H_

#include <atomic>
#include <memory>
#include <optional>

#include "graph/link.h"
#include "graph/media_buffer.h"
#include "graph/media_format.h"
#include "graph/node.h"

namespace mvp::graph {

class INode;
class InputPort;
class OutputPort;

/// Input port — data consumption endpoint of a node.
/// Connected to an upstream OutputPort via a Link.
class InputPort {
  public:
    explicit InputPort(INode* owner) : owner_(owner) {}

    /// Pull the next usable buffer from the upstream Link. Blocks if empty.
    /// Stale (pre-seek) and malformed buffers are dropped here so consumers
    /// never have to check for them.
    /// Returns nullopt if the link is aborted.
    std::optional<MediaBuffer> Pull();

    /// Like Pull(), but returns nullopt instead of blocking when nothing
    /// usable is queued.
    std::optional<MediaBuffer> TryPull();

    /// Wake one fan-in consumer on push (including EOS) or abort. Bind
    /// before starting the graph; returns false if no active Link exists.
    bool BindReadySignal(const std::shared_ptr<LinkReadySignal>& signal);

    /// Bind the graph-wide seek generation counter. Called by
    /// MediaGraph::Connect; the port only ever reads it.
    void BindSeekEpoch(const std::atomic<int>* epoch) { seek_epoch_ = epoch; }

    /// Set the format capabilities this port accepts.
    void SetCaps(FormatCaps caps) { caps_ = std::move(caps); }
    const FormatCaps& Caps() const { return caps_; }

    /// Get/set the negotiated format (set after successful Connect).
    void SetFormat(MediaFormat format) { format_ = std::move(format); }
    const MediaFormat& Format() const { return format_; }

    INode* Owner() const { return owner_; }
    OutputPort* Peer() const { return peer_; }
    bool IsConnected() const { return peer_ != nullptr; }

  private:
    friend class OutputPort;

    /// False for stale (older seek epoch) and malformed buffers.
    bool Usable(const MediaBuffer& buf) const;

    int CurrentEpoch() const {
        return seek_epoch_ ? seek_epoch_->load(std::memory_order_acquire) : 0;
    }

    INode* owner_;
    OutputPort* peer_{nullptr};
    FormatCaps caps_;
    MediaFormat format_;
    // Link is owned by the OutputPort that created it.
    Link* link_{nullptr};
    const std::atomic<int>* seek_epoch_{nullptr};
};

/// Output port — data production endpoint of a node.
/// Handles routing: Passive downstream → sync Process(); Active → Link.
class OutputPort {
  public:
    explicit OutputPort(INode* owner) : owner_(owner) {}

    /// Connect this output to a downstream input port.
    /// Creates a Link if the downstream node is Active.
    /// @param capacity  Buffering limits for that Link. No default: forgetting
    ///                  it must be a compile error, not a silent loss of
    ///                  backpressure.
    /// Returns false for a null peer. Caps are checked later by MediaGraph::Negotiate.
    bool Connect(InputPort* peer, LinkCapacity capacity);

    /// Push a buffer to the downstream node.
    /// - If downstream is Passive: calls Process() synchronously
    ///   and routes the emitted buffers further downstream.
    /// - If downstream is Active: enqueues into the Link.
    /// Returns false once a downstream Link has been aborted (the graph is
    /// stopping), so producers can stop working early.
    bool Push(MediaBuffer buf);

    /// Set the format capabilities this port can produce.
    void SetCaps(FormatCaps caps) { caps_ = std::move(caps); }
    const FormatCaps& Caps() const { return caps_; }

    /// Get/set the negotiated format.
    /// If already connected, automatically propagates to downstream InputPort.
    void SetFormat(MediaFormat format) {
        format_ = format;
        if (peer_) {
            peer_->SetFormat(format);
        }
    }
    const MediaFormat& Format() const { return format_; }

    INode* Owner() const { return owner_; }
    InputPort* Peer() const { return peer_; }
    bool IsConnected() const { return peer_ != nullptr; }

    /// Access the underlying link (only exists for Active downstream).
    Link* GetLink() const { return link_.get(); }

    /// Flush the link if it exists.
    void FlushLink();

    /// Abort the link if it exists.
    void AbortLink();

  private:
    INode* owner_;
    InputPort* peer_{nullptr};
    FormatCaps caps_;
    MediaFormat format_;
    std::unique_ptr<Link> link_;
};

/// DeclareCaps of a node that passes video frames on in the format it gets
/// them: accepts what the next node accepts, but never packets or audio.
void RelayVideoFrameCaps(InputPort& input, OutputPort& output);

}  // namespace mvp::graph

#endif  // MVP_GRAPH_PORT_H_
