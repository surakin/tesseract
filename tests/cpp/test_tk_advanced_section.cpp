#include <catch2/catch_test_macros.hpp>

#include "views/settings/AdvancedSection.h"
#include "views/settings/SettingBinder.h"

using tesseract::views::AdvancedSection;
using tesseract::views::SettingBinder;
using tesseract::views::SettingKey;

TEST_CASE("AdvancedSection: the call format checkbox stores and reports StrictCallSpec",
          "[advanced_section]")
{
    auto& s = tesseract::Settings::instance();
    const bool was = s.strict_call_spec;
    s.strict_call_spec = false;
    SettingBinder binder;
    SettingKey last{};
    binder.on_changed = [&last](SettingKey k)
    {
        last = k;
    };
    AdvancedSection sec{binder};
    sec.strict_call_spec_checkbox()->on_change(true);
    CHECK(s.strict_call_spec);
    CHECK(last == SettingKey::StrictCallSpec);
    s.strict_call_spec = was;
}
