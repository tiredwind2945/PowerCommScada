#pragma once

#include <QtTypes>

namespace PowerComm::ControlWire {
// Stored engineering capacity, not a command queue or concurrent execution budget.
inline constexpr qsizetype MaximumForwardControlPoints = 2048;
inline constexpr qsizetype MaximumForwardControlActions = 2 * MaximumForwardControlPoints;
inline constexpr qsizetype MaximumForwardControlRoutes = 8192;
inline constexpr qsizetype MaximumForwardControlChannelModes = 256;
inline constexpr qsizetype MaximumForwardControlEditOperations = 256;
inline constexpr qsizetype MaximumForwardControlRouteBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaximumForwardControlCatalogBytes = 16 * 1024 * 1024;
}
