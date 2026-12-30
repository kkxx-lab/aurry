#pragma once

#include "core/interfaces.hpp"
#include "core/sql_utils.hpp"

#include <QMetaObject>
#include <QObject>

#include <atomic>
#include <concepts>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace aurry::ui {

// ============================================================================
// UiChannelScope — Crash-Proof, Race-Free, Zero-.join() Qt 6 × C++26 Async Scope
// ============================================================================
// Solves three structural hazards in Qt + background-engine communication:
// 1. Eliminates dangling raw `this` UAF when a widget is destroyed while work finishes.
// 2. Eliminates Qt's thread-safety data race from reading QPointer<QObject> on worker threads.
// 3. Eliminates GUI-thread blocking std::thread::join() by pairing a leaf mutex ControlBlock
//    with IQueryEngine::cancel_prefix() on destruction.
// 4. Moves rvalue Payloads directly into Qt 6.8 QMetaObject::invokeMethod (zero shared_ptr wrap!).
class UiChannelScope final {
public:
    UiChannelScope(QObject* owner, IQueryEngine* engine, std::string channelPrefix)
        : engine_(engine),
          prefix_(std::move(channelPrefix)),
          ctrl_(std::make_shared<ControlBlock>(owner)) {
        attachOwnerDestroyed(owner);
    }

    ~UiChannelScope() {
        QObject::disconnect(destroyConn_);
        ctrl_->invalidate();
        cancelAll();
    }

    UiChannelScope(const UiChannelScope&) = delete;
    UiChannelScope& operator=(const UiChannelScope&) = delete;
    UiChannelScope(UiChannelScope&&) = delete;
    UiChannelScope& operator=(UiChannelScope&&) = delete;

    void setPrefix(std::string newPrefix) {
        if (prefix_ == newPrefix) return;
        cancelAll();
        prefix_ = std::move(newPrefix);
    }

    [[nodiscard]] const std::string& prefix() const noexcept { return prefix_; }
    [[nodiscard]] IQueryEngine* engine() const noexcept { return engine_; }
    [[nodiscard]] bool isAlive() const noexcept {
        return ctrl_->alive.load(std::memory_order_acquire);
    }

    // Build hierarchical channel name: "<prefix>:<subChannel>" (or "<subChannel>" if prefix empty)
    [[nodiscard]] std::string channel(std::string_view subChannel) const {
        if (prefix_.empty()) return std::string(subChannel);
        if (subChannel.empty()) return prefix_;
        std::string out;
        out.reserve(prefix_.size() + subChannel.size() + 1);
        out.append(prefix_);
        if (prefix_.back() != ':') out.push_back(':');
        out.append(subChannel);
        return out;
    }

    // Advance and return monotonic generation token for `subChannel`
    [[nodiscard]] uint64_t nextGen(std::string_view subChannel) {
        return slotFor(subChannel)->gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    }

    [[nodiscard]] uint64_t currentGen(std::string_view subChannel) const noexcept {
        if (auto it = slots_.find(subChannel); it != slots_.end()) {
            return it->second->gen.load(std::memory_order_acquire);
        }
        return 0;
    }

    [[nodiscard]] bool isCurrent(std::string_view subChannel, uint64_t gen) const noexcept {
        return currentGen(subChannel) == gen;
    }

    // Cancel all in-flight tasks under `<prefix>:<subChannel>` and bump its generation
    void cancelSub(std::string_view subChannel) {
        (void)nextGen(subChannel);
        if (engine_) {
            const std::string ch = channel(subChannel);
            if (!ch.empty()) {
                engine_->cancel_prefix(ch);
            }
        }
    }

    // Bump every tracked sub-channel generation and cancel `<prefix>` atomically (non-blocking!)
    void cancelAll() {
        for (auto& [k, slot] : slots_) {
            (void)k;
            slot->gen.fetch_add(1, std::memory_order_acq_rel);
        }
        if (engine_ && !prefix_.empty()) {
            engine_->cancel_prefix(prefix_);
        }
    }

    // Wrap a GUI-thread callback `void(Payload)` for safe invocation from any worker thread.
    template <typename Payload, std::invocable<Payload&&> UiFn>
    [[nodiscard]] auto bind(std::string_view subChannel, uint64_t gen, UiFn&& uiFn) {
        auto slot = slotFor(subChannel);
        auto ctrl = ctrl_;
        return [ctrl = std::move(ctrl), slot = std::move(slot), gen,
                fn = std::forward<UiFn>(uiFn)](Payload payload) mutable {
            // Fast lock-free reject for destroyed scope or superseded generation
            if (!ctrl->alive.load(std::memory_order_acquire) ||
                slot->gen.load(std::memory_order_acquire) != gen) {
                return;
            }
            // Leaf lock guarantees `target` cannot begin ~QObject while QMetaCallEvent is posted
            std::lock_guard<std::mutex> lock(ctrl->mu);
            if (!ctrl->target) return;
            QMetaObject::invokeMethod(
                ctrl->target,
                [ctrl, slot, gen, p = std::move(payload), fn = std::move(fn)]() mutable {
                    if (!ctrl->alive.load(std::memory_order_acquire) ||
                        slot->gen.load(std::memory_order_acquire) != gen) {
                        return;
                    }
                    fn(std::move(p));
                },
                Qt::QueuedConnection);
        };
    }

    // Overload for 2-argument streaming callbacks such as `submit_profile_columns_brief_stream(batch, isFinal)`
    template <typename Arg1, typename Arg2, std::invocable<Arg1&&, Arg2&&> UiFn>
    [[nodiscard]] auto bind2(std::string_view subChannel, uint64_t gen, UiFn&& uiFn) {
        auto slot = slotFor(subChannel);
        auto ctrl = ctrl_;
        return [ctrl = std::move(ctrl), slot = std::move(slot), gen,
                fn = std::forward<UiFn>(uiFn)](Arg1 a1, Arg2 a2) mutable {
            if (!ctrl->alive.load(std::memory_order_acquire) ||
                slot->gen.load(std::memory_order_acquire) != gen) {
                return;
            }
            std::lock_guard<std::mutex> lock(ctrl->mu);
            if (!ctrl->target) return;
            QMetaObject::invokeMethod(
                ctrl->target,
                [ctrl, slot, gen, v1 = std::move(a1), v2 = std::move(a2), fn]() mutable {
                    if (!ctrl->alive.load(std::memory_order_acquire) ||
                        slot->gen.load(std::memory_order_acquire) != gen) {
                        return;
                    }
                    fn(std::move(v1), std::move(v2));
                },
                Qt::QueuedConnection);
        };
    }

    // Zero-argument callback overload
    template <std::invocable UiFn>
    [[nodiscard]] auto bindVoid(std::string_view subChannel, uint64_t gen, UiFn&& uiFn) {
        auto slot = slotFor(subChannel);
        auto ctrl = ctrl_;
        return [ctrl = std::move(ctrl), slot = std::move(slot), gen,
                fn = std::forward<UiFn>(uiFn)]() mutable {
            if (!ctrl->alive.load(std::memory_order_acquire) ||
                slot->gen.load(std::memory_order_acquire) != gen) {
                return;
            }
            std::lock_guard<std::mutex> lock(ctrl->mu);
            if (!ctrl->target) return;
            QMetaObject::invokeMethod(
                ctrl->target,
                [ctrl, slot, gen, fn = std::move(fn)]() mutable {
                    if (!ctrl->alive.load(std::memory_order_acquire) ||
                        slot->gen.load(std::memory_order_acquire) != gen) {
                        return;
                    }
                    fn();
                },
                Qt::QueuedConnection);
        };
    }

private:
    struct ControlBlock {
        explicit ControlBlock(QObject* t) noexcept : target(t) {}

        std::mutex mu;
        QObject* target = nullptr;
        std::atomic<bool> alive{true};

        void invalidate() noexcept {
            alive.store(false, std::memory_order_release);
            std::lock_guard<std::mutex> lock(mu);
            target = nullptr;
        }
    };

    struct GenSlot {
        std::atomic<uint64_t> gen{0};
    };

    void attachOwnerDestroyed(QObject* owner) {
        if (!owner) return;
        destroyConn_ = QObject::connect(owner, &QObject::destroyed, owner, [ctrl = ctrl_]() {
            ctrl->invalidate();
        });
    }

    std::shared_ptr<GenSlot> slotFor(std::string_view subChannel) {
        if (auto it = slots_.find(subChannel); it != slots_.end()) {
            return it->second;
        }
        auto slot = std::make_shared<GenSlot>();
        slots_.emplace(std::string(subChannel), slot);
        return slot;
    }

    IQueryEngine* engine_ = nullptr;
    std::string prefix_;
    std::shared_ptr<ControlBlock> ctrl_;
    QMetaObject::Connection destroyConn_;
    StringMap<std::shared_ptr<GenSlot>> slots_;
};

} // namespace aurry::ui
