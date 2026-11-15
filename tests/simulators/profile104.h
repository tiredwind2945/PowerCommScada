#pragma once
#include <QString>

// Deterministic per-channel blocks keep the mixed profile identical across runs.
inline bool valid104Profile(const QString &profile)
{
    return profile=="analog" || profile=="analog-heavy" || profile=="status-heavy";
}
inline quint8 profile104Type(const QString &profile, quint64 index, quint64 channels)
{
    if (profile=="analog") return 13;
    return (index/channels)%10 < (profile=="analog-heavy" ? 8U : 2U) ? 13 : 1;
}
