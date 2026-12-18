/*
  ==============================================================================
    Biltroy Scope  -  ScopeUserSettings.h

    The user's own settings, which follow the user from project to project
    (kevin-jenkins/biltroy-bench-backlog#59 and #73). One small XML file:

      Windows  %APPDATA%\Biltroy Audio\Biltroy Scope.settings
      macOS    ~/Library/Application Support/Biltroy Audio/Biltroy Scope.settings
      Linux    ~/.config/Biltroy Audio/Biltroy Scope.settings

    It holds:
      palette   the curves' colours, by the theme's name (palette::all)
      defaults  the settings a new Scope opens with: Post's saved state as a
                project keeps it, without the stored curves (those are
                measurements, not settings). A project's own state, when the
                host loads one, replaces it.

    A missing or damaged file, or a value this build doesn't know, means
    the factory settings. Every change is one load, change and save under a
    lock shared by every process, so two Scopes can't lose each other's
    change; and a file that exists but can't be opened (another program
    holding it) is never overwritten, so one setting can't wipe the other.
    Open windows in this process hear of a new palette at once; a window
    in another process (a host that runs plugins apart) takes it up when
    its About opens.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Theme/ScopeTheme.h"

namespace scope
{
class UserSettings
{
public:
    static constexpr const char* kPaletteKey  = "palette";
    static constexpr const char* kDefaultsKey = "defaults";

    //==========================================================================
    // The data palette (#73).

    // The palette's name, or the standard one's when nothing (or a name this
    // build doesn't know) is saved.
    static juce::String paletteName()
    {
        const auto name = open()->getValue (kPaletteKey);
        return find (name) != nullptr ? name : juce::String (standardName());
    }
    static const ::biltroy::theme::DataPalette& palette() { return *find (paletteName()); }
    // Saves the palette and tells every open Scope window in this process.
    // False (and no one told) if it isn't a palette or can't be written.
    static bool setPaletteName (const juce::String& name)
    {
        if (find (name) == nullptr) return false;
        if (! change ([&name] (juce::PropertiesFile& f) { f.setValue (kPaletteKey, name); })) return false;
        listeners().call ([] (Listener& l) { l.userPaletteChanged(); });
        return true;
    }

    // An open window, told when the palette changes. Message thread.
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void userPaletteChanged() = 0;
    };
    static void addListener    (Listener* l) { listeners().add (l); }
    static void removeListener (Listener* l) { listeners().remove (l); }

    // The palettes the theme has, by name.
    static const ::biltroy::theme::DataPalette* find (const juce::String& name)
    {
        for (const auto& p : ::biltroy::theme::palette::all)
            if (name == p.name) return p.colours;
        return nullptr;
    }
    static const char* standardName() { return "standard"; }

    //==========================================================================
    // The defaults a new Scope opens with (#59).

    // Keeps Post's saved state (getStateInformation) as the defaults, without
    // its stored curves. False if it isn't Post's state or can't be written.
    static bool saveDefaults (const juce::MemoryBlock& postState)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (postState.getData(), (int) postState.getSize());
        if (xml == nullptr || ! xml->hasTagName (kPostStateTag)) return false;
        while (auto* refs = xml->getChildByName (kReferencesTag))
            xml->removeChildElement (refs, true);
        return change ([&xml] (juce::PropertiesFile& f) { f.setValue (kDefaultsKey, xml.get()); });
    }
    // The saved defaults, or none: only a whole Post state (its tag, a
    // version and the UI tree Post always writes), so a cut-off one is none.
    static std::unique_ptr<juce::XmlElement> defaults()
    {
        auto xml = open()->getXmlValue (kDefaultsKey);
        const bool whole = xml != nullptr && xml->hasTagName (kPostStateTag)
                        && xml->getIntAttribute ("version", 0) >= 1 && xml->getChildByName ("UI") != nullptr;
        return whole ? std::move (xml) : nullptr;
    }
    static bool hasDefaults() { return defaults() != nullptr; }
    // Back to the factory settings for new windows. False if it can't be written.
    static bool resetDefaults()
    {
        return change ([] (juce::PropertiesFile& f) { f.removeValue (kDefaultsKey); });
    }
    // Gives a new Post the saved defaults, if there are any.
    static void applyDefaults (juce::AudioProcessor& post)
    {
        if (const auto xml = defaults())
        {
            juce::MemoryBlock mb;
            juce::AudioProcessor::copyXmlToBinary (*xml, mb);
            post.setStateInformation (mb.getData(), (int) mb.getSize());
        }
    }

    //==========================================================================
    // The update check (#172, ScopeUpdateCheck.h): on unless turned off, for
    // the machine; when any Scope last checked, and the newest version seen.

    static constexpr const char* kUpdateCheckKey   = "updateCheck";
    static constexpr const char* kUpdateCheckedKey = "updateCheckedAt";
    static constexpr const char* kLatestVersionKey = "latestVersion";

    static bool updateCheckOn() { return open()->getBoolValue (kUpdateCheckKey, true); }
    // False if it can't be written.
    static bool setUpdateCheckOn (bool on)
    {
        return change ([on] (juce::PropertiesFile& f) { f.setValue (kUpdateCheckKey, on); });
    }
    // True for the one caller that may ask the server now: the check is on,
    // and the last check (by any Scope) was at least everyMs ago, or is
    // dated after now (a clock set back). Takes the turn under the lock, so
    // two Scopes opening together don't both ask. False also if the file
    // can't be written: no turn can be kept, so no request.
    static bool claimUpdateCheck (juce::int64 nowMs, juce::int64 everyMs)
    {
        // Not due: no write. Due: decided again under the lock.
        if (! updateCheckDue (*open(), nowMs, everyMs)) return false;
        bool mine = false;
        const bool saved = change ([&] (juce::PropertiesFile& f)
        {
            mine = updateCheckDue (f, nowMs, everyMs);
            if (mine) f.setValue (kUpdateCheckedKey, juce::String (nowMs));
        });
        return mine && saved;
    }
    static bool updateCheckDue (const juce::PropertiesFile& f, juce::int64 nowMs, juce::int64 everyMs)
    {
        const auto last = f.getValue (kUpdateCheckedKey).getLargeIntValue();
        return f.getBoolValue (kUpdateCheckKey, true) && (last <= 0 || last > nowMs || nowMs - last >= everyMs);
    }
    static juce::String latestVersion() { return open()->getValue (kLatestVersionKey); }
    static bool setLatestVersion (const juce::String& v)
    {
        return change ([&v] (juce::PropertiesFile& f) { f.setValue (kLatestVersionKey, v); });
    }

    //==========================================================================
    // Where the file is. A test points it elsewhere; an empty file goes back
    // to the user's own.
    static juce::File file()
    {
        if (fileOverride() != juce::File()) return fileOverride();
        return options().getDefaultFile();
    }
    // A test run's own file. The first call also fixes the run's lock to one
    // of its own (see lock()), whatever a test does with the file later.
    static void setFileForTest (const juce::File& f) { fileOverride() = f; lock(); }
    static const juce::String& lockNameForTest() { lock(); return lockName(); }

private:
    static constexpr const char* kPostStateTag  = "PlugNspectrPostState";
    static constexpr const char* kReferencesTag = "References";

    // One lock per settings file, machine-wide: every Scope shares the user's.
    // A test run's own file gets a lock of its own, named on the first use
    // (setFileForTest makes that the first), so test runs side by side never
    // wait on each other or on a Scope in a host.
    static juce::String& lockName() { static juce::String n; return n; }
    static juce::InterProcessLock& lock()
    {
        static juce::InterProcessLock l ([] { return lockName() = lockNameFor (fileOverride()); }());
        return l;
    }
public:
    // The lock's name for a settings file: the user's (none given) is the one
    // every installed Scope takes, so it never changes.
    static juce::String lockNameFor (const juce::File& testFile)
    {
        return testFile == juce::File() ? juce::String ("BiltroyScopeUserSettings")
                                        : "BiltroyScopeUserSettings-" + juce::String::toHexString (testFile.getFullPathName().hashCode64());
    }
private:

    // Loads, changes and saves the file under the lock, so no other Scope's
    // change lands between. Refuses (false, nothing written) a file that is
    // there but can't be opened: saving would drop what it holds. One that
    // opens but isn't a settings file is replaced.
    template <typename Fn>
    static bool change (Fn&& fn)
    {
        const juce::InterProcessLock::ScopedLockType locked (lock());
        if (! locked.isLocked()) return false;
        auto f = open();
        if (held (*f)) return false;
        fn (*f);
        return f->save();
    }

    static juce::PropertiesFile::Options options()
    {
        juce::PropertiesFile::Options o;
        o.applicationName     = "Biltroy Scope";
       #if JUCE_LINUX
        o.folderName          = ".config/Biltroy Audio";   // under ~; JUCE would make a visible ~/Biltroy Audio
       #else
        o.folderName          = "Biltroy Audio";
       #endif
        o.filenameSuffix      = "settings";
        o.osxLibrarySubFolder = "Application Support";
        o.storageFormat       = juce::PropertiesFile::storeAsXML;
        o.millisecondsBeforeSaving = -1;   // saved only when asked
        o.processLock         = &lock();   // re-entrant: change() already holds it
        return o;
    }
    // The file, loaded. One that another program holds for a moment (a
    // virus scanner reading what was just written) is waited for, up to
    // half a second.
    static std::unique_ptr<juce::PropertiesFile> open()
    {
        auto f = std::make_unique<juce::PropertiesFile> (file(), options());
        for (int i = 0; i < 25 && held (*f); ++i)
        {
            juce::Thread::sleep (20);
            f = std::make_unique<juce::PropertiesFile> (file(), options());
        }
        return f;
    }
    // There, but couldn't be opened (as opposed to opened and not a settings file).
    static bool held (const juce::PropertiesFile& f)
    {
        return ! f.isValidFile() && file().existsAsFile() && juce::FileInputStream (file()).failedToOpen();
    }
    static juce::File& fileOverride() { static juce::File f; return f; }
    static juce::ListenerList<Listener>& listeners() { static juce::ListenerList<Listener> l; return l; }
};
} // namespace scope
