#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>

//==============================================================================
// What a tab exports (kevin-jenkins/biltroy-bench-backlog#58): the numbers
// behind its graph as one table, x then one column per curve, with the
// settings it was taken with. Each tab builds it from its own typed result;
// the window's snapshot menu writes it as CSV, the same for every tab.
//==============================================================================
namespace pns::exporting
{
struct Column
{
    juce::String name;            // "Post (dB)": the unit in brackets
    std::vector<double> values;   // one per x; NaN where the curve has no value
};

struct Table
{
    juce::String tab;                                             // the tab's name
    std::vector<std::pair<juce::String, juce::String>> settings;  // what it was taken with
    juce::String xName;                                           // "Frequency (Hz)"
    std::vector<double> x;
    std::vector<Column> columns;

    bool empty() const
    {
        for (const auto& c : columns)
            for (double v : c.values)
                if (std::isfinite (v)) return false;
        return true;
    }
    // A column's values, as many as x, NaN where `valid` is false.
    Column& add (const juce::String& name)
    {
        columns.push_back ({ name, std::vector<double> (x.size(), std::numeric_limits<double>::quiet_NaN()) });
        return columns.back();
    }
    // A curve on its own x (a stored curve's grid, another lane's time): its
    // points join x in order, the other columns empty there, and a point on
    // an x already there (to a float's precision: stored grids are floats)
    // shares its row. x stays ascending.
    void addOn (const juce::String& name, const std::vector<double>& xs, const std::vector<double>& vs)
    {
        auto same = [] (double a, double b) { return std::abs (a - b) <= 1.0e-6 * std::max (1.0, std::abs (a)); };
        std::vector<double> nx = x;
        nx.insert (nx.end(), xs.begin(), xs.end());
        std::sort (nx.begin(), nx.end());   // NaN x has no row: callers give finite ones
        nx.erase (std::unique (nx.begin(), nx.end(), same), nx.end());
        auto rowOf = [&] (double v)
        {
            auto it = std::lower_bound (nx.begin(), nx.end(), v);
            if (it != nx.begin() && (it == nx.end() || ! same (*it, v)) && same (*(it - 1), v)) --it;
            return (size_t) (it - nx.begin());
        };
        const auto nan = std::numeric_limits<double>::quiet_NaN();
        for (auto& c : columns)
        {
            std::vector<double> nv (nx.size(), nan);
            for (size_t i = 0; i < x.size() && i < c.values.size(); ++i) nv[rowOf (x[i])] = c.values[i];
            c.values = std::move (nv);
        }
        Column col { name, std::vector<double> (nx.size(), nan) };
        for (size_t i = 0; i < xs.size() && i < vs.size(); ++i) col.values[rowOf (xs[i])] = vs[i];
        x = std::move (nx);
        columns.push_back (std::move (col));
    }
};

// A tab that can export: the table of what it shows now (empty if nothing).
class Source
{
public:
    virtual ~Source() = default;
    virtual Table exportTable() const = 0;
};

// Seven significant digits: finer than any readout the tabs show, so a
// curve read back matches the one drawn. Always a decimal point, whatever
// locale the host has set.
inline juce::String number (double v)
{
    if (! std::isfinite (v)) return {};
    thread_local std::ostringstream s = []
    {
        std::ostringstream o;   // one per thread, set up once: a big table has a million cells
        o.imbue (std::locale::classic());
        o.precision (7);
        return o;
    }();
    s.str ({});
    s << v;
    return s.str();
}

inline juce::String quoted (const juce::String& s)
{
    if (! s.containsAnyOf (",\"\r\n#")) return s;
    return "\"" + s.replace ("\"", "\"\"") + "\"";
}

// "# Biltroy Scope: <tab>", a "# key: value" line per setting, the header
// row, then a row per x. A curve with no value at an x leaves its cell empty.
inline juce::String toCsv (const Table& t)
{
    juce::String out;
    const juce::String nl = "\r\n";
    out << "# Biltroy Scope: " << t.tab.replaceCharacters ("\r\n", "  ") << nl;
    for (const auto& [k, v] : t.settings)
        out << "# " << k.replaceCharacters ("\r\n", "  ") << ": " << v.replaceCharacters ("\r\n", "  ") << nl;
    out << quoted (t.xName);
    for (const auto& c : t.columns) out << "," << quoted (c.name);
    out << nl;
    for (size_t i = 0; i < t.x.size(); ++i)
    {
        out << number (t.x[i]);
        for (const auto& c : t.columns) out << "," << (i < c.values.size() ? number (c.values[i]) : juce::String());
        out << nl;
    }
    return out;
}

// One CSV line's fields (quotes as toCsv writes them).
inline juce::StringArray fields (const juce::String& line)
{
    juce::StringArray f;
    juce::String cur;
    bool inQuotes = false;
    for (auto p = line.getCharPointer(); ! p.isEmpty(); ++p)
    {
        const auto c = *p;
        if (inQuotes)
        {
            if (c == '"')
            {
                if (*(p + 1) == '"') { cur << '"'; ++p; }
                else inQuotes = false;
            }
            else cur << juce::String::charToString (c);
        }
        else if (c == '"')  inQuotes = true;
        else if (c == ',') { f.add (cur); cur.clear(); }
        else                cur << juce::String::charToString (c);
    }
    f.add (cur);
    return f;
}

// toCsv read back: what a spreadsheet would see. None if it isn't one.
inline std::optional<Table> fromCsv (const juce::String& csv)
{
    juce::StringArray lines;
    lines.addLines (csv);
    lines.removeEmptyStrings();
    Table t;
    int i = 0;
    for (; i < lines.size() && lines[i].startsWith ("#"); ++i)
    {
        const auto body = lines[i].substring (1).trimStart();
        if (i == 0 && body.startsWith ("Biltroy Scope:")) { t.tab = body.fromFirstOccurrenceOf (":", false, false).trim(); continue; }
        t.settings.push_back ({ body.upToFirstOccurrenceOf (":", false, false), body.fromFirstOccurrenceOf (": ", false, false) });
    }
    if (i >= lines.size()) return std::nullopt;
    const auto head = fields (lines[i++]);
    t.xName = head[0];
    for (int c = 1; c < head.size(); ++c) t.columns.push_back ({ head[c], {} });
    for (; i < lines.size(); ++i)
    {
        const auto row = fields (lines[i]);
        if (row.size() != head.size()) return std::nullopt;
        auto num = [] (const juce::String& s)
        {
            return s.isEmpty() ? std::numeric_limits<double>::quiet_NaN() : s.getDoubleValue();
        };
        t.x.push_back (num (row[0]));
        for (int c = 1; c < row.size(); ++c) t.columns[(size_t) c - 1].values.push_back (num (row[c]));
    }
    return t;
}
} // namespace pns::exporting
