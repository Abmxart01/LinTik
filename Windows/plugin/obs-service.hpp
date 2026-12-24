#pragma once

namespace tiklite {

inline constexpr const char *kServiceTypeId = "tiklite_live";
inline constexpr const char *kServiceLabel = "TikTok Live";
inline constexpr const char *kLiveMonitorUrl =
    "https://livecenter.tiktok.com/live_monitor?lang=en-US";
inline constexpr const char *kAccessApplyUrl =
    "https://tiktok.com/falcon/live_g/live_access_pc_apply/result/index.html?id=GL6399433079641606942&lang=en-US";
inline constexpr const char *kSupportUrl = "https://sociabuzz.com/gixs07/tribe";

void registerObsService();
bool isActiveObsServiceTikLite();
void closeActiveBroadcastAsync();

} // namespace tiklite
