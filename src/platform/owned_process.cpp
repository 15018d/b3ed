// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Короткая регистрация завершения: callback никогда не ждёт I/O или выход ребёнка.
#include "platform/owned_process.hpp"

namespace b3ed::platform {
void ProcessControl::cancel() {
    cancelled_ = true;
    const std::scoped_lock lock(mutex_);
    if (terminate_) terminate_();
}
ProcessBinding::ProcessBinding(std::shared_ptr<ProcessControl> control, std::function<void()> terminate)
    : control_(std::move(control)) {
    const std::scoped_lock lock(control_->mutex_);
    control_->terminate_ = std::move(terminate);
    if (control_->cancelled_ && control_->terminate_) control_->terminate_();
}
ProcessBinding::~ProcessBinding() { reset(); }
void ProcessBinding::reset() {
    if (!control_) return;
    {
        const std::scoped_lock lock(control_->mutex_); control_->terminate_ = {};
    }
    control_.reset();
}
}  // namespace b3ed::platform
