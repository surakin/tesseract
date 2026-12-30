#include "view_test_util.h"
#include "views/MessageListView.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using tesseract::views::MessageListView;
using tesseract::views::MessageRowData;

TEST_CASE("a message that is no longer failed loses its failure tooltip", "[message_list]")
{
    vt::Stage stage;
    auto list = tk::create_root_widget<MessageListView>(&stage.host);
    MessageRowData row;
    row.kind = MessageRowData::Kind::Text;
    row.event_id = "$a";
    row.sender = "@me:x";
    row.sender_name = "Me";
    row.is_own = true;
    row.body = "hello";
    row.pending_state = MessageRowData::PendingState::Failed;
    row.pending_txn_id = "t1";
    row.pending_recoverable = true;
    row.pending_error = "boom";
    const tk::Rect r{0, 0, 800, 600};
    const auto paint = [&]
    {
        stage.layout(*list, r);
        auto pc = stage.pc();
        pc.host = &stage.host;
        list->paint(pc);
    };
    list->set_messages({row}, false);
    stage.host.set_root(list.get());
    paint();

    const tk::Rect box = list->row_world_rect(0);
    stage.host.dispatch_pointer_move({box.x + box.w / 2, box.y + box.h / 2});
    paint();

    // Find the warning mark by its tooltip.
    tk::Point mark{};
    bool found = false;
    for (float y = box.y; y < box.y + box.h && !found; y += 3)
    {
        for (float x = box.x; x < box.x + box.w && !found; x += 3)
        {
            stage.host.dispatch_pointer_move({x, y});
            found = stage.host.tooltip_text_ == "boom";
            mark = {x, y};
        }
    }
    REQUIRE(found);

    row.pending_state = MessageRowData::PendingState::None;
    list->update_message(0, row);
    stage.host.dispatch_pointer_move({box.x + 1, box.y + 1}); // drop the old tooltip
    paint();
    stage.host.tooltip_text_.clear();
    stage.host.dispatch_pointer_move(mark);
    CHECK(stage.host.tooltip_text_.empty());
}
