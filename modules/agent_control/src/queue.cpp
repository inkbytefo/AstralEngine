#include "astral/agent_control/server.hpp"

#include <algorithm>
#include <chrono>

namespace astral::agent_control {

RpcResponse AgentCommandQueue::submit(RpcRequest request, uint32_t timeout_ms) {
    auto call = std::make_shared<PendingCall>();
    const bool has_id = request.has_id;
    const core::JsonValue req_id = request.id;
    call->request = std::move(request);

    {
        std::scoped_lock lock(mutex_);
        if (shutting_down_) {
            return has_id
                       ? RpcResponse::fail(req_id, RpcError::make(RpcErrorCode::kInternalError,
                                                                  "Agent server is shutting down"))
                       : RpcResponse::notification_ack();
        }
        if (queue_.size() >= max_pending_) {
            return has_id ? RpcResponse::fail(req_id, RpcError::make(RpcErrorCode::kQueueFull,
                                                                     "Agent command queue is full"))
                          : RpcResponse::notification_ack();
        }
        queue_.push_back(call);
    }

    std::unique_lock call_lock(call->mutex);
    const bool finished = call->cv.wait_for(call_lock, std::chrono::milliseconds(timeout_ms),
                                            [&]() { return call->done; });
    if (!finished) {
        call->cancelled = true;
        return has_id
                   ? RpcResponse::fail(req_id, RpcError::make(RpcErrorCode::kTimeout,
                                                              "Timed out waiting for main thread"))
                   : RpcResponse::notification_ack();
    }
    return has_id ? std::move(call->response) : RpcResponse::notification_ack();
}

size_t AgentCommandQueue::drain(const CommandRegistry& registry, const RpcContext& ctx,
                                size_t max_requests) {
    size_t processed = 0U;
    while (processed < max_requests) {
        std::shared_ptr<PendingCall> call;
        {
            std::scoped_lock lock(mutex_);
            if (queue_.empty()) {
                break;
            }
            call = std::move(queue_.front());
            queue_.pop_front();
        }

        {
            std::scoped_lock call_lock(call->mutex);
            if (call->cancelled) {
                continue;
            }
        }

        RpcResponse resp = registry.dispatch(call->request, ctx);
        {
            std::scoped_lock call_lock(call->mutex);
            call->response = std::move(resp);
            call->done = true;
        }
        call->cv.notify_one();
        ++processed;
    }
    return processed;
}

void AgentCommandQueue::shutdown() {
    std::deque<std::shared_ptr<PendingCall>> pending;
    {
        std::scoped_lock lock(mutex_);
        shutting_down_ = true;
        pending.swap(queue_);
    }
    for (auto& call : pending) {
        {
            std::scoped_lock call_lock(call->mutex);
            call->response = call->request.has_id
                                 ? RpcResponse::fail(call->request.id,
                                                     RpcError::make(RpcErrorCode::kInternalError,
                                                                    "Agent server shutting down"))
                                 : RpcResponse::notification_ack();
            call->done = true;
        }
        call->cv.notify_one();
    }
}

void AgentCommandQueue::reset(size_t max_pending) {
    std::scoped_lock lock(mutex_);
    max_pending_ = std::max<size_t>(max_pending, 1U);
    shutting_down_ = false;
}

size_t AgentCommandQueue::pending_count() const {
    std::scoped_lock lock(mutex_);
    return queue_.size();
}

} // namespace astral::agent_control
