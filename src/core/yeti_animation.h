// Frame selection only. The visitor state machine owns translation, target, jump,
// scare and landing events; never replay the demonstration's baked motion.
#pragma once
namespace snow {
struct YetiState;
int YetiPoseFrame(const YetiState& y, bool reducedMotion);
}  // namespace snow
