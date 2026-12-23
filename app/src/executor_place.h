// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Where the frame executor runs while the audio mixer works (executor_place.cpp). On the Switch only; elsewhere nothing.
namespace nfscarbon::executor_place {
// The executor, once, when it has its cores (mask) and its priority.
void SetExecutor(unsigned mask);
// The audio mixer's thread: just before it waits for its next block (false), just after it has one to mix (true).
void Mixer(bool busy);
// The preparer, at each new command list; the executor, at the end of each.
void ListOpened();
void ListDone();
// With the handoff's report, every 10 s.
void Report();
}  // namespace nfscarbon::executor_place
