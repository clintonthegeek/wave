// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace Wave::App
{

/// Non-secret connection metadata. Passwords and server session tokens are
/// deliberately not represented by this persisted value type.
struct ConnectionProfile
{
    QString id;
    QString name;
    QString actorAddress;
    QString endpoint;
    QString conversationHost;
    bool local = true;
};

} // namespace Wave::App
