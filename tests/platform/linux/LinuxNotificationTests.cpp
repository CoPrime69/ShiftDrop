// A finished batch's notification on Linux (src/platform/linux/app/Notifications.h): the same
// title, text, click and buttons as Windows' toast for the same batch (tests/ToastXmlTests.cpp).
#include "platform/linux/app/Notifications.h"

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::linuxapp;

using Button = NotificationSpec::Button;

TEST(LinuxNotifications, OneOutputOpensOrShowsIt)
{
    toast::Content c;
    c.title = L"Converted to PNG";
    c.text = L"photo.png, next to the original.";
    c.outputs = { L"/home/u/Pictures/photo.png" };
    const auto spec = NotificationFor(c);
    EXPECT_EQ(spec.title, "Converted to PNG");
    EXPECT_EQ(spec.body, "photo.png, next to the original.");
    EXPECT_EQ(spec.defaultAction, "app.reveal");   // a click shows it, as the toast's launch does
    EXPECT_EQ(spec.defaultPaths, std::vector<std::string>{ "/home/u/Pictures/photo.png" });
    EXPECT_EQ(spec.buttons, (std::vector<Button>{ { "Open", "app.open", { "/home/u/Pictures/photo.png" } },
                                                  { "Open folder", "app.reveal", { "/home/u/Pictures/photo.png" } } }));
}

TEST(LinuxNotifications, SeveralOutputsAreShownNotOpened)
{
    toast::Content c;
    c.title = L"4 files converted to PNG";
    c.outputs = { L"/a/1.png", L"/a/2.png", L"/b/3.png", L"/b/4.png" };
    const auto spec = NotificationFor(c);
    EXPECT_EQ(spec.body, "");
    EXPECT_EQ(spec.defaultPaths.size(), 4u);
    EXPECT_EQ(spec.buttons, (std::vector<Button>{ { "Open folder", "app.reveal", { "/a/1.png", "/a/2.png", "/b/3.png", "/b/4.png" } } }));
}

TEST(LinuxNotifications, AFailureHasNothingToOpen)
{
    toast::Content c;
    c.title = L"Couldn't convert photo.heic";
    c.text = L"The file is damaged.";
    c.failed = true;
    auto spec = NotificationFor(c);
    EXPECT_TRUE(spec.defaultAction.empty());
    EXPECT_TRUE(spec.buttons.empty());
    // Some made and some not: a click still shows what was made, but no buttons, as on Windows.
    c.outputs = { L"/a/1.png" };
    spec = NotificationFor(c);
    EXPECT_EQ(spec.defaultAction, "app.reveal");
    EXPECT_TRUE(spec.buttons.empty());
}

TEST(LinuxNotifications, NamesStayWhole)
{
    toast::Content c;
    c.title = L"Converted \x201Crésumé\x201D";
    c.outputs = { L"/home/u/résumé \U0001F600.pdf" };
    const auto spec = NotificationFor(c);
    EXPECT_EQ(spec.title, "Converted \xE2\x80\x9Cr\xC3\xA9sum\xC3\xA9\xE2\x80\x9D");
    EXPECT_EQ(spec.defaultPaths.front(), "/home/u/r\xC3\xA9sum\xC3\xA9 \xF0\x9F\x98\x80.pdf");
    GNotification* n = MakeNotification(spec);
    ASSERT_NE(n, nullptr);
    g_object_unref(n);
}
