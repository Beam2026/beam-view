#pragma once

#include <QString>
#include <QVariant>

class StreamingPreferences;

// Beam (P21): a stream's settings are upstream's defaults plus Beam's flags, and nothing else.
//
// Upstream reads every preference from this program's registry key (HKCU\Software\Beam\beam-view),
// which holds whatever the machine last had -- and which any program running as this user can
// write. So a preference Beam forgot to pass, or one a program planted, changed a Beam stream with
// nobody choosing it. StreamingPreferences::reload() now reads through DefaultsOnly, and the
// registry is never consulted for a preference. (The key still holds this install's identity and
// remembered hosts, which are not preferences and are read elsewhere.)
namespace BeamPreferences
{

// Stands in for QSettings in StreamingPreferences::reload(): every key reads as its default.
class DefaultsOnly
{
public:
    QVariant value(const QString& key, const QVariant& defaultValue = QVariant()) const
    {
        Q_UNUSED(key);
        return defaultValue;
    }
};

// What Beam fixes whatever the defaults say, after reload() and before any flag is parsed. No flag
// sets these, so no command line can change them either.
void applyFixed(StreamingPreferences* preferences);

}
