#include "views/UserInfo.h"

TEST_CASE("an account strip with no display name shows the Matrix ID once", "[user-info]")
{
    vt::Stage stage;
    const tk::Rect r{0, 0, 300, 76};

    tesseract::views::UserInfo unnamed;
    unnamed.set_user_id("@sample:example.org");
    const auto got = vp_snapshot(stage, unnamed, r);

    // The same strip with the ID as its name and no second line.
    tesseract::views::UserInfo reference;
    reference.set_display_name("@sample:example.org");
    CHECK(got == vp_snapshot(stage, reference, r));
}
