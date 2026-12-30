#ifndef DTCOLOR_HPP
#define DTCOLOR_HPP

#include <QColor>
#include <QVector>
#include <QtGlobal>
#include <algorithm>
#include <cmath>

// Warning colors use absolute DT, in seconds.
// |DT| below 0.50 stays the normal color.
constexpr float kDtNormalBelow = 0.50f;
// 0.50 inclusive to 1.00 exclusive is yellow.
constexpr float kDtYellowBelow = 1.00f;
// 1.00 inclusive to 1.50 exclusive is orange.
constexpr float kDtOrangeBelow = 1.50f;
// 1.50 inclusive to 2.00 exclusive is red.
constexpr float kDtRedBelow = 2.00f;
// 2.00 and above is intense red; 2.50 and above is the strongest red.
constexpr float kDtIntenseFrom = 2.50f;

// Band and mode follow the local clock only when at least this many recent
// decodes are present and at least two thirds of them share one offset.
constexpr int kDtClockMinDecodes = 2;
constexpr float kDtClockCluster = 0.40f;

enum class DtBand
{
  Normal,
  Yellow,
  Orange,
  Red,
  IntenseRed
};

inline DtBand dtBand (float dt)
{
  float const magnitude = std::fabs (dt);
  if (magnitude < kDtNormalBelow)
    {
      return DtBand::Normal;
    }
  if (magnitude < kDtYellowBelow)
    {
      return DtBand::Yellow;
    }
  if (magnitude < kDtOrangeBelow)
    {
      return DtBand::Orange;
    }
  if (magnitude < kDtRedBelow)
    {
      return DtBand::Red;
    }
  return DtBand::IntenseRed;
}

inline float dtBandProgress (float dt)
{
  float const magnitude = std::fabs (dt);
  switch (dtBand (dt))
    {
    case DtBand::Yellow:
      return (magnitude - kDtNormalBelow) / (kDtYellowBelow - kDtNormalBelow);
    case DtBand::Orange:
      return (magnitude - kDtYellowBelow) / (kDtOrangeBelow - kDtYellowBelow);
    case DtBand::Red:
      return (magnitude - kDtOrangeBelow) / (kDtRedBelow - kDtOrangeBelow);
    case DtBand::IntenseRed:
      if (magnitude >= kDtIntenseFrom)
        {
          return 1.f;
        }
      return (magnitude - kDtRedBelow) / (kDtIntenseFrom - kDtRedBelow);
    case DtBand::Normal:
      break;
    }
  return 0.f;
}

inline QColor mixColor (QColor const& from, QColor const& to, float amount)
{
  if (amount < 0.f)
    {
      amount = 0.f;
    }
  if (amount > 1.f)
    {
      amount = 1.f;
    }
  auto mix = [amount] (int a, int b)
  {
    return int (a + amount * (b - a) + 0.5f);
  };
  return QColor {mix (from.red (), to.red ())
                 , mix (from.green (), to.green ())
                 , mix (from.blue (), to.blue ())};
}

// DT-field colors for one station. Invalid colors mean "leave the default".
inline QColor dtFieldForeground (float dt)
{
  float const progress = dtBandProgress (dt);
  switch (dtBand (dt))
    {
    case DtBand::Yellow:
      return mixColor (QColor {140, 100, 0}, QColor {110, 70, 0}, progress);
    case DtBand::Orange:
      return mixColor (QColor {180, 70, 0}, QColor {150, 40, 0}, progress);
    case DtBand::Red:
      return mixColor (QColor {190, 0, 0}, QColor {150, 0, 0}, progress);
    case DtBand::IntenseRed:
      return mixColor (QColor {160, 0, 0}, QColor {110, 0, 0}, progress);
    case DtBand::Normal:
      break;
    }
  return QColor {};
}

inline QColor dtFieldBackground (float dt)
{
  float const progress = dtBandProgress (dt);
  switch (dtBand (dt))
    {
    case DtBand::Yellow:
      return mixColor (QColor {255, 236, 120}, QColor {255, 214, 40}, progress);
    case DtBand::Orange:
      return mixColor (QColor {255, 186, 80}, QColor {255, 140, 0}, progress);
    case DtBand::Red:
      return mixColor (QColor {255, 90, 90}, QColor {230, 30, 30}, progress);
    case DtBand::IntenseRed:
      return mixColor (QColor {210, 0, 0}, QColor {150, 0, 0}, progress);
    case DtBand::Normal:
      break;
    }
  return QColor {};
}

inline QColor dtChromeBackground (float dt, QColor const& base)
{
  QColor const warning = dtFieldBackground (dt);
  if (!warning.isValid ())
    {
      return QColor {};
    }
  // Keep a little of the widget's own color so the mode is still recognizable,
  // then move toward the warning color as |DT| grows inside the band.
  QColor const start = base.isValid () ? base : QColor {255, 255, 255};
  return mixColor (start, warning, 0.72f + 0.28f * dtBandProgress (dt));
}

inline QColor dtChromeForeground (float dt)
{
  switch (dtBand (dt))
    {
    case DtBand::Red:
    case DtBand::IntenseRed:
      return QColor {255, 255, 255};
    case DtBand::Yellow:
    case DtBand::Orange:
    case DtBand::Normal:
      break;
    }
  return QColor {0, 0, 0};
}

// Median DT of the recent band-window decodes. An even count averages the
// two middle values so one late station does not become the whole offset.
inline float medianDt (QVector<float> dts)
{
  if (dts.isEmpty ())
    {
      return 0.f;
    }
  std::sort (dts.begin (), dts.end ());
  int const middle = dts.size () / 2;
  if ((dts.size () % 2) == 1)
    {
      return dts.at (middle);
    }
  return 0.5f * (dts.at (middle - 1) + dts.at (middle));
}

// If most recent decodes share a large DT of the same sign, return that
// shared offset. Otherwise return false and leave band and mode unchanged.
inline bool clockDtFromDecodes (QVector<float> const& dts, float * clock_dt)
{
  if (dts.size () < kDtClockMinDecodes || !clock_dt)
    {
      return false;
    }

  float const median = medianDt (dts);
  if (std::fabs (median) < kDtNormalBelow)
    {
      return false;
    }

  int agreeing = 0;
  for (float const dt : dts)
    {
      bool const same_sign = (median > 0.f && dt > 0.f) || (median < 0.f && dt < 0.f);
      if (same_sign
          && std::fabs (dt) >= kDtNormalBelow
          && std::fabs (dt - median) <= kDtClockCluster)
        {
          ++agreeing;
        }
    }

  // Most means at least two thirds of the recent decodes.
  if (agreeing * 3 < dts.size () * 2)
    {
      return false;
    }

  *clock_dt = median;
  return true;
}

#endif
