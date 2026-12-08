#pragma once

#include <QString>

// Relay was renamed to Oriel. On first start, copy the old Chromium profile
// and settings to the new names so a linked WhatsApp session survives.
// Nothing is moved or deleted: the old files stay until the user removes them.
void importLegacyRelayData(const QString &legacyProfile, const QString &profile,
                           const QString &legacySettings, const QString &settings);
