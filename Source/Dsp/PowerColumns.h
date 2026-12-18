/*
  ==============================================================================
    PowerColumns.h
    Thousands of spectrum bins onto a few hundred pixel columns: the bins in
    each column are averaged as power, not as dB, so a narrow peak keeps its
    energy and a deep notch does not drag the column to the floor.

    The caller says which column a frequency lands in; consecutive bins in
    the same column make one point. A column with no bin makes none.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <climits>
#include <cmath>
#include <vector>

namespace scope
{

struct PowerColumn { int column; float db; };

// Bins 1.. of `db` (bin k at k * binHz) from loHz to hiHz. columnOf(f)
// gives a frequency's column; it must not decrease as f rises.
template <typename ColumnOf>
std::vector<PowerColumn> powerColumns (const std::vector<float>& db, double binHz,
                                       double loHz, double hiHz, ColumnOf&& columnOf)
{
    std::vector<PowerColumn> out;
    int col = INT_MIN, cnt = 0;
    double sp = 0.0;
    auto emit = [&]
    {
        if (cnt == 0) return;
        out.push_back ({ col, (float) (10.0 * std::log10 (juce::jmax (sp / cnt, 1.0e-30))) });
    };
    for (size_t k = 1; k < db.size(); ++k)
    {
        const double f = (double) k * binHz;
        if (f < loHz) continue;
        if (f > hiHz) break;
        const int c = columnOf (f);
        if (c != col) { emit(); col = c; cnt = 0; sp = 0.0; }
        sp += std::pow (10.0, db[k] / 10.0);
        ++cnt;
    }
    emit();
    return out;
}

} // namespace scope
