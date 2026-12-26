// The frame every page stands in (src/ui/layout.h): the TV-safe area and the line of hints. The pages' own measures are
// checked in tests/host/test_ui2.cpp.

#include "check.h"
#include "../../src/ui/layout.h"

using namespace layout;

TEST(layout_frame) {
    CHECK_EQ(SAFE_RIGHT, 1824.0f);
    CHECK_EQ(SAFE_BOTTOM, 1026.0f);
    CHECK_EQ(CONTENT_W, SAFE_RIGHT - SAFE_X);
    CHECK_EQ(HINTS_Y + HINTS_H, SAFE_BOTTOM);
    CHECK(CONTENT_BOTTOM < HINTS_RULE_Y && HINTS_RULE_Y < HINTS_Y);
    // three buttons at their widest still leave the page's width
    CHECK(3 * buttons::MAX_W + 2 * buttons::GAP <= CONTENT_W && buttons::MIN_W < buttons::MAX_W);
}
