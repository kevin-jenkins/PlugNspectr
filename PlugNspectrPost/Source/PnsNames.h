/*
  ==============================================================================
    PnsNames.h  -  product names in Post's interface.

    The same Post interface ships as PlugNspectr Post (with a separate
    PlugNspectr Pre) and inside Biltroy Scope (one plugin, both ends: backlog
    #77). Biltroy Scope builds with PNS_SCOPE_BUILD; PlugNspectr's wording is
    unchanged.
  ==============================================================================
*/

#pragma once

namespace PnsNames
{
#ifdef PNS_SCOPE_BUILD
    inline constexpr const char* kProduct      = "Biltroy Scope";
    inline constexpr const char* kPreBlock     = "Biltroy Scope";
    inline constexpr const char* kPostBlock    = "Biltroy Scope";
    inline constexpr const char* kNeedsBoth    = "Biltroy Scope needs one instance before the plugin and one after it.";
    inline constexpr const char* kPreFirst     = "the first Biltroy Scope must come before the plugin you want to analyze.";
    inline constexpr const char* kSearching    = "Searching for the first Scope...";
    inline constexpr const char* kVersionClash = "Can't reach the other Biltroy Scope: a different version is loaded somewhere. Update both, then restart the host.";
    inline constexpr const char* kTwoPres      = "Two Biltroy Scopes are sending. Only the first one is used: remove the other.";
    inline constexpr const char* kNoPreSignal  = "No Pre signal - insert a Biltroy Scope before this plugin";
#else
    inline constexpr const char* kProduct      = "PlugNspectr";
    inline constexpr const char* kPreBlock     = "PlugNspectr Pre";
    inline constexpr const char* kPostBlock    = "PlugNspectr Post";
    inline constexpr const char* kNeedsBoth    = "PlugNspectr requires both Pre and Post plugins to be active.";
    inline constexpr const char* kPreFirst     = "PlugNspectr Pre must come before the plugin you want to analyze.";
    inline constexpr const char* kSearching    = "Searching for PlugNspectr Pre...";
    inline constexpr const char* kVersionClash = "Can't reach PlugNspectr Pre: a different version of PlugNspectr is loaded somewhere. Update Pre and Post together, then restart the host.";
    inline constexpr const char* kTwoPres      = "Two PlugNspectr Pre plugins are active. Only the first one is used: remove the other.";
    inline constexpr const char* kNoPreSignal  = "No Pre signal \xe2\x80\x94 insert PlugNspectrPre before this plugin";
#endif
}
