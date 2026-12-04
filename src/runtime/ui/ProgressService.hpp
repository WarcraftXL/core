// SPDX-License-Identifier: GPL-3.0-or-later
// The progress service ("wxl.progress"): native progress windows for the extensions, closed when their owner is disabled.

#pragma once

namespace wxl::runtime::ui::progress
{
    /// Publishes wxl.progress and registers its take-back.
    void Publish();
}
