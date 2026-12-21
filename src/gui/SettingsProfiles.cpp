#include "SettingsProfiles.hpp"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSaveFile>
#include <QSettings>

namespace gui::profiles {

namespace {
constexpr const char* kFormat = "Fallout 4 Multiplexer settings profile";
constexpr const char* kInUse = "profileInUse";

QString group(const QString& name) { return "profiles/" + name + "/"; }
} // namespace

const QStringList& keys()
{
    static const QStringList k = {
        "compile/outputCount",         "compile/autoOutputs",
        "compile/prefix",              "compile/strategy",
        "compile/merge",               "compile/light",
        "compile/lightHeadroom",       "compile/translatePrevis",
        "compile/mergeCellConfig",     "compile/mergeWholeTypes",
        "compile/applyPatchPlan",      "compile/brokenReferencesAsNull",
        "compile/unusedMasterPlaceholders", "compile/redirectMasters",
        "compile/noRedirect",          "compile/newQuestsAndNpcs",
        "compile/movePrecombinedCells", "compile/patch",
        "compile/patchOnly",           "compile/autoMerge",
        "compile/allowReturn",         "compile/rules",
        "analysis/excluded",           "analysis/compileCreationClub",
        "analysis/onlySelected",       "analysis/selected",
        "analysis/allTypes",           "diagnostics/recorder",
        "diagnostics/loadMonitor",     "archives/f4seLoader",
    };
    return k;
}

QString cleanName(const QString& name)
{
    QString n = name.trimmed();
    n.replace('/', '-').replace('\\', '-');
    return n.left(60).trimmed();
}

QStringList names()
{
    QSettings s;
    s.beginGroup("profiles");
    auto out = s.childGroups();
    out.sort(Qt::CaseInsensitive);
    return out;
}

bool save(const QString& rawName)
{
    const QString name = cleanName(rawName);
    if (name.isEmpty())
        return false;
    QSettings s;
    s.remove("profiles/" + name);
    for (const auto& k : keys())
        if (s.contains(k))
            s.setValue(group(name) + k, s.value(k));
    s.setValue(group(name) + "saved", true); // a profile of all defaults still has a group
    s.setValue(kInUse, name);
    s.sync();
    return true;
}

bool load(const QString& name)
{
    QSettings s;
    if (!s.contains(group(name) + "saved"))
        return false;
    for (const auto& k : keys()) {
        if (s.contains(group(name) + k))
            s.setValue(k, s.value(group(name) + k));
        else
            s.remove(k); // not set when the profile was saved: back to its default
    }
    s.setValue(kInUse, name);
    s.sync();
    return true;
}

void remove(const QString& name)
{
    if (cleanName(name).isEmpty())
        return;
    QSettings s;
    s.remove("profiles/" + cleanName(name));
    if (s.value(kInUse).toString() == cleanName(name))
        s.remove(kInUse);
}

QString inUse()
{
    QSettings s;
    const QString name = s.value(kInUse).toString();
    return !name.isEmpty() && s.contains(group(name) + "saved") ? name : QString();
}

bool changedSinceUse()
{
    const QString name = inUse();
    if (name.isEmpty())
        return false;
    QSettings s;
    for (const auto& k : keys()) {
        const bool here = s.contains(k), there = s.contains(group(name) + k);
        if (here != there)
            return true;
        const QVariant now = s.value(k), then = s.value(group(name) + k);
        if (here && (now.toString() != then.toString() || now.toStringList() != then.toStringList()))
            return true;
    }
    return false;
}

bool exportTo(const QString& name, const QString& file, QString* error)
{
    QSettings s;
    if (!s.contains(group(name) + "saved")) {
        *error = "There is no profile named " + name + ".";
        return false;
    }
    QJsonObject values;
    for (const auto& k : keys())
        if (s.contains(group(name) + k))
            values[k] = QJsonValue::fromVariant(s.value(group(name) + k));
    QJsonObject root{{"format", kFormat}, {"name", name}, {"settings", values}};
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson()) < 0 || !f.commit()) {
        *error = "Could not write " + file + ": " + f.errorString();
        return false;
    }
    return true;
}

QString importFrom(const QString& file, QString* error, const QString& rename)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 1 << 20) {
        *error = "Could not read " + file + ".";
        return {};
    }
    const auto doc = QJsonDocument::fromJson(f.readAll());
    const auto root = doc.object();
    if (root.value("format").toString() != kFormat || !root.value("settings").isObject()) {
        *error = file + " is not a settings profile saved by this app.";
        return {};
    }
    const QString name = cleanName(rename.isEmpty() ? root.value("name").toString() : rename);
    if (name.isEmpty()) {
        *error = "The profile has no name.";
        return {};
    }
    const auto values = root.value("settings").toObject();
    QSettings s;
    s.remove("profiles/" + name);
    for (const auto& k : keys()) // only the keys a profile holds: nothing else in the file is read
        if (values.contains(k)) {
            const auto v = values.value(k);
            if (v.isBool() || v.isDouble() || v.isString() || v.isArray())
                s.setValue(group(name) + k, v.isArray() ? QVariant(v.toVariant().toStringList()) : v.toVariant());
        }
    s.setValue(group(name) + "saved", true);
    s.sync();
    return name;
}

} // namespace gui::profiles
