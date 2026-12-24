// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT
#include "app_tests.h"

#include <cmath>
#include <tuple>

#include "imgui_te_engine.h"
#include "imgui_te_context.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "implot/implot.h"
#include "implot/implot_internal.h"
#include "rocprofvis_appwindow.h"
#include "rocprofvis_project.h"
#include "rocprofvis_trace_view.h"
#include "rocprofvis_timeline_selection.h"
#include "rocprofvis_analysis_view.h"
#include "rocprofvis_events_view.h"
#include "rocprofvis_timeline_view.h"
#include "rocprofvis_flame_track_item.h"
#include "rocprofvis_hotkey_manager.h"
#include "rocprofvis_measurement_controller.h"
#include "rocprofvis_minimap.h"
#include "rocprofvis_event_search.h"
#include "rocprofvis_summary_view.h"
#include "icons/rocprovfis_icon_defines.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_settings_panel.h"
#include "rocprofvis_utils.h"
#include "rocprofvis_data_provider.h"
#include "model/rocprofvis_trace_data_model.h"
#include "model/rocprofvis_timeline_model.h"
#include "compute/rocprofvis_compute_view.h"
#include "compute/rocprofvis_compute_selection.h"
#include "model/compute/rocprofvis_compute_data_model.h"
#include "widgets/rocprofvis_tab_container.h"
#include "rocprofvis_view_test_access.h"
#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
#    include "agenticprofiling/rocprofvis_ai_assistant.h"
#    include "agenticprofiling/rocprofvis_ai_tools.h"
#    include "agenticprofiling/rocprofvis_ai_trace_links.h"
#endif
using namespace RocProfVis::View;

namespace
{
    TraceView* GetTraceViewOrSkip(ImGuiTestContext* ctx)
    {
        AppWindow* app = AppWindow::GetInstance();
        Project* project = app->GetCurrentProject();
        // A null project means the db never opened (a real regression); fail hard.
        // A non-null project of the wrong view type is an expected wrong-db skip.
        IM_CHECK_RETV(project != nullptr, nullptr);
        TraceView* tv = dynamic_cast<TraceView*>(project->GetView().get());
        if (tv == nullptr)
        {
            ctx->LogWarning("SKIP: no trace view loaded (open a system/trace profile to exercise this)");
            return nullptr;
        }
        return tv;
    }

    ComputeView* GetComputeViewOrSkip(ImGuiTestContext* ctx)
    {
        AppWindow* app = AppWindow::GetInstance();
        Project* project = app->GetCurrentProject();
        IM_CHECK_RETV(project != nullptr, nullptr);
        ComputeView* cv = dynamic_cast<ComputeView*>(project->GetView().get());
        if (cv == nullptr)
        {
            ctx->LogWarning("SKIP: no compute view loaded (open a compute profile to exercise this)");
            return nullptr;
        }
        return cv;
    }

// SetRef(ImGuiWindow*) strcpy's the window's full path into the fixed
// 256-byte ImGuiTestContext::RefStr. Nested child windows exceed that, and
// glibc's fortified strcpy aborts the process. Referencing by ID resolves the
// same window without copying its name.
void SetRefWindow(ImGuiTestContext* ctx, ImGuiWindow* window)
{
    IM_CHECK(window != nullptr);
    ctx->SetRef(ImGuiTestRef(window->ID));
}

// With ROC_OPTIQ_TEST_CAPTURE_DIR set, saves the whole window as
// <dir>/<name>.png for visual review; a no-op otherwise.
void CaptureForReview(ImGuiTestContext* ctx, const char* name)
{
    const char* dir = std::getenv("ROC_OPTIQ_TEST_CAPTURE_DIR");
    if (dir == nullptr || dir[0] == '\0') return;
    if (ctx->EngineIO->ScreenCaptureFunc == nullptr)
    {
        std::fprintf(stderr, "capture skipped (%s): the graphics backend has no capture\n",
                     name);
        return;
    }
    // Saved test-engine settings may have turned captures off.
    ctx->EngineIO->ConfigCaptureEnabled = true;
    ctx->CaptureReset();
    std::snprintf(ctx->CaptureArgs->InOutputFile, sizeof(ctx->CaptureArgs->InOutputFile),
                  "%s/%s.png", dir, name);
    // The whole window: with no rect or windows given the capture is empty.
    const ImGuiViewport* viewport     = ImGui::GetMainViewport();
    ctx->CaptureArgs->InCaptureRect   = ImRect(viewport->Pos,
                                               ImVec2(viewport->Pos.x + viewport->Size.x,
                                                      viewport->Pos.y + viewport->Size.y));
    ctx->CaptureArgs->InPadding       = 0.0f;
    const bool saved = ctx->CaptureScreenshot(ImGuiCaptureFlags_IncludeOtherWindows |
                                              ImGuiCaptureFlags_HideMouseCursor);
    std::fprintf(stderr, "capture %s (error=%d): %s (%dx%d)\n",
                 saved ? "saved" : "failed", ctx->IsError() ? 1 : 0,
                 ctx->CaptureArgs->InOutputFile,
                 static_cast<int>(ctx->CaptureArgs->OutImageSize.x),
                 static_cast<int>(ctx->CaptureArgs->OutImageSize.y));
}

// Flame-graph event bars are raw draw_list rects registered with the Test
// Engine via IMGUI_TEST_ENGINE_ITEM_ADD under the track's "FV" child window.
// These helpers gather that window's bars and pick reliably clickable targets
// by width: the widest two avoid 1px slivers a click would miss, and give
// multi-select tests two distinct targets on the same lane.

// Finds the two widest bars under `flame_window_id`. out_second may stay empty
// if fewer than two bars exist. Returns the number found (0, 1, or 2).
int WidestFlameBars(ImGuiTestContext* ctx, unsigned int flame_window_id,
                    ImGuiTestItemInfo& out_first, ImGuiTestItemInfo& out_second)
{
    if(flame_window_id == 0) return 0;
    ImGuiTestItemList bars;
    ctx->GatherItems(&bars, ImGuiTestRef(flame_window_id));

    int   found        = 0;
    float first_width  = -1.0f;
    float second_width = -1.0f;
    for(const ImGuiTestItemInfo& bar : bars)
    {
        const float width = bar.RectFull.GetWidth();
        if(width > first_width)
        {
            out_second   = out_first;
            second_width = first_width;
            out_first    = bar;
            first_width  = width;
        }
        else if(width > second_width)
        {
            out_second   = bar;
            second_width = width;
        }
        found = found < 2 ? found + 1 : 2;
    }
    return found;
}

bool FirstEventScreenCenter(ImGuiTestContext* ctx, unsigned int flame_window_id,
                            ImVec2& out_center)
{
    ImGuiTestItemInfo first, second;
    if(WidestFlameBars(ctx, flame_window_id, first, second) < 1) return false;
    out_center = first.RectFull.GetCenter();
    return true;
}

bool TwoEventScreenCenters(ImGuiTestContext* ctx, unsigned int flame_window_id,
                           ImVec2& out_first, ImVec2& out_second)
{
    ImGuiTestItemInfo first, second;
    if(WidestFlameBars(ctx, flame_window_id, first, second) < 2) return false;
    out_first  = first.RectFull.GetCenter();
    out_second = second.RectFull.GetCenter();
    return true;
}

// Finds the first pair of bars that overlap in time but sit on different
// rows, returning their centers. Only overlapping bars meaningfully test
// selection -- well-separated bars have disjoint hit-regions and resolve
// correctly regardless, so clicking them would prove nothing.
bool TwoStackedEventScreenCenters(ImGuiTestContext* ctx, unsigned int flame_window_id,
                                  ImVec2& out_first, ImVec2& out_second)
{
    if(flame_window_id == 0) return false;
    ImGuiTestItemList bars;
    ctx->GatherItems(&bars, ImGuiTestRef(flame_window_id));

    const int count = bars.GetSize();
    // Skip bars too thin to reliably click.
    const float kMinClickWidth = 4.0f;
    for(int i = 0; i < count; i++)
    {
        const ImGuiTestItemInfo* a = bars.GetByIndex(i);
        if(a->RectFull.GetWidth() < kMinClickWidth) continue;
        // Two bars are on different rows if their centers are more than half a
        // bar-height apart.
        const float row_threshold = a->RectFull.GetHeight() * 0.5f;
        for(int j = i + 1; j < count; j++)
        {
            const ImGuiTestItemInfo* b = bars.GetByIndex(j);
            if(b->RectFull.GetWidth() < kMinClickWidth) continue;
            const bool overlap_x = a->RectFull.Min.x < b->RectFull.Max.x &&
                                   b->RectFull.Min.x < a->RectFull.Max.x;
            const bool diff_row =
                fabsf(a->RectFull.GetCenter().y - b->RectFull.GetCenter().y) > row_threshold;
            if(overlap_x && diff_row)
            {
                out_first  = a->RectFull.GetCenter();
                out_second = b->RectFull.GetCenter();
                return true;
            }
        }
    }
    return false;
}

// What the Reset View button does. TimelineView::ResetView also forgets the
// trace bounds, which only reloading the trace restores.
void
reset_timeline_view(TraceView& view, TimelineView& timeline)
{
    const TimelineModel& model = view.GetDataProvider()->DataModel().GetTimeline();
    timeline.MoveToPosition(model.GetStartTime(), model.GetEndTime(), 0.0, false);
}

// Opens the "Track Options" gear menu for the flame track whose FV child window
// is fv_id and returns the submenu window (nullptr on failure). Pass the fv_id
// of the track the caller asserts on, so the menu and the assertion target the
// same track. Menu entries are matched by DebugLabel substring: their labels
// carry icon-padding spaces and their ids change every run. Caller must
// PopupCloseAll().
ImGuiWindow* OpenTrackGearMenu(ImGuiTestContext* ctx, unsigned int fv_id)
{
    if(fv_id == 0)
    {
        ctx->LogWarning("SKIP: no rendered flame track to open a gear menu on");
        return nullptr;
    }
    ImGuiWindow* fv = ImGui::FindWindowByID(fv_id);
    if(fv == nullptr || fv->ParentWindow == nullptr) return nullptr;

    // A track's FV and MetaData Area windows are the two children of one
    // per-track container, so the sibling of this FV is the right meta window.
    ImGuiWindow* container = fv->ParentWindow;
    ImGuiWindow* meta      = nullptr;
    for(ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
    {
        if(w->WasActive && w->ParentWindow == container &&
           strstr(w->Name, "MetaData Area"))
        {
            meta = w;
            break;
        }
    }
    if(meta == nullptr)
    {
        ctx->LogWarning("SKIP: flame track has no MetaData Area window");
        return nullptr;
    }

    ctx->MouseMoveToPos(ImVec2(meta->Pos.x + meta->Size.x * 0.5f,
                               meta->Pos.y + meta->Size.y * 0.5f));
    ctx->MouseClick(ImGuiMouseButton_Right);
    ctx->Yield(3);

    ImGuiTestItemList items;
    ctx->GatherItems(&items, "//$FOCUSED");
    ImGuiID gear_id = 0;
    for(int i = 0; i < items.GetSize(); i++)
        if(strstr(items[i]->DebugLabel, "Track Options")) { gear_id = items[i]->ID; break; }
    if(gear_id == 0) return nullptr;

    ctx->ItemClick(gear_id);
    ctx->Yield(3);

    for(ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if(w->WasActive && strstr(w->Name, "Track Options###Menu")) return w;
    return nullptr;
}

// Clicks a control in an open gear submenu whose label contains `label`.
// Returns false if no gathered item matches.
bool ClickGearMenuItem(ImGuiTestContext* ctx, ImGuiWindow* menu, const char* label)
{
    SetRefWindow(ctx, menu);
    ImGuiTestItemList items;
    ctx->GatherItems(&items, "");
    for(int i = 0; i < items.GetSize(); i++)
        if(strstr(items[i]->DebugLabel, label))
        {
            ctx->ItemClick(items[i]->ID);
            return true;
        }
    return false;
}

// The track sidebar renders into a child window whose name embeds the split
// container's address, so there is no stable ref to it. Scan the active windows.
// Other views build left/right splits too, so a match only counts once the
// sidebar's own "Project" tree node is found inside it.
ImGuiWindow* FindSidebarWindow(ImGuiTestContext* ctx)
{
    for(ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
    {
        if(!w->WasActive || strstr(w->Name, "LeftColumn") == nullptr) continue;
        if(ctx->ItemExists(ImHashStr("Project", 0, w->ID))) return w;
    }
    return nullptr;
}

// Resolve a track's sidebar row button by id, not by DebugLabel. ImGui only
// records a label for items that pass clipping, and the sidebar scrolls, so a row
// below the fold gathers with an empty label. The button's id is the track name
// hashed over the row's id scope, stable at any scroll position. ItemClick scrolls
// the row into view on its own.
ImGuiID TrackButtonId(ImGuiTestItemList& items, const std::string& name)
{
    for(int i = 0; i < items.GetSize(); i++)
        if(items[i]->ID == ImHashStr(name.c_str(), 0, items[i]->ParentID))
            return items[i]->ID;
    return 0;
}

// Ctrl-click toggles one track row and keeps the rest of the selection. A plain
// click would replace the selection with that track.
void CtrlClick(ImGuiTestContext* ctx, ImGuiID id)
{
    ctx->KeyDown(ImGuiMod_Ctrl);
    ctx->ItemClick(id);
    ctx->KeyUp(ImGuiMod_Ctrl);
}

// Restores show_summary when it goes out of scope. The Summary tests set it
// true to drive their load path; without this, that state would leak into
// later tests and cover the timeline.
struct ShowSummaryGuard
{
    bool prev;
    ShowSummaryGuard()
        : prev(SettingsManager::GetInstance().GetAppWindowSettings().show_summary)
    {
    }
    ~ShowSummaryGuard()
    {
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = prev;
    }
};

// Puts every Kernel Details panel in a box (2 x 2 grid) and the kernel rail in
// table mode for the test's lifetime, then restores the view's
// layout. Panels outside a box are not rendered, so their widgets would never
// submit the ImGui windows/items the compute tests look for.
struct ComputePanelsGuard
{
    ComputeKernelDetailsView*                        kd;
    ComputeKernelDetailsViewTestPeer::LayoutSettings prev;
    explicit ComputePanelsGuard(ComputeView* cv)
        : kd(cv ? ComputeViewTestPeer{*cv}.KernelDetailsPtr() : nullptr)
    {
        if(!kd)
        {
            return;
        }
        ComputeKernelDetailsViewTestPeer::LayoutSettings& s = Layout();
        prev                = s;
        s.show_kernel_list  = true;
        s.kernel_list_table = true;
        s.layout_template   = static_cast<int32_t>(ComputeLayoutTemplate::kGrid);
        for(int32_t slot = 0; slot < COMPUTE_LAYOUT_MAX_SLOTS; ++slot)
        {
            s.slots[slot] = slot;
        }
        ComputeKernelDetailsViewTestPeer{*kd}.FillEmptySlots();
    }
    ~ComputePanelsGuard()
    {
        if(kd)
        {
            Layout() = prev;
        }
    }
    // The view's layout; only valid when kd is set.
    ComputeKernelDetailsViewTestPeer::LayoutSettings& Layout() const
    {
        return ComputeKernelDetailsViewTestPeer{*kd}.Layout();
    }
};

// Stops comparing when it goes out of scope, so a failed check cannot leave
// compare mode on for the next test.
struct CompareGuard
{
    ComputeKernelDetailsViewTestPeer& peer;
    ~CompareGuard() { peer.StopCompare(); }
};

// A and B fetch separately, so polls until both have landed and the metric
// tables carry computed B - A percentages.
void WaitForCompareDeltas(ImGuiTestContext* ctx, const ComputeTableViewTestPeer& peer)
{
    for (int i = 0; i < 300; i++)
    {
        if (!peer.CompareLoading() && !peer.FetchPending() && peer.DeltaPctCellCount() > 0)
            break;
        ctx->Yield(2);
    }
}

// Restores an action's hotkey binding when it goes out of scope, so a test that
// rebinds it doesn't leak the change into later tests or the user's settings.
struct HotkeyBindingGuard
{
    HotkeyActionId action;
    HotkeyBinding  prev;
    explicit HotkeyBindingGuard(HotkeyActionId a)
        : action(a)
        , prev(HotkeyManager::GetInstance().GetBinding(a))
    {
    }
    ~HotkeyBindingGuard() { HotkeyManager::GetInstance().SetBinding(action, prev); }
};

// Restores the tab set and active tab that existed when constructed, so a test
// that opens extra dbs (sys_shared_db_open_dedups_and_switches) doesn't leave
// stray tabs and a changed current project for the next test. The kTabClosed
// event that frees the project is queued, so the destructor yields to drain it.
struct TabStateGuard
{
    ImGuiTestContext* ctx;
    TabContainer*     tc;
    std::vector<std::string> start_ids;
    std::string              start_active_id;

    TabStateGuard(ImGuiTestContext* c, TabContainer* t) : ctx(c), tc(t)
    {
        if(!tc) return;
        for(const TabItem* tab : tc->GetTabs()) start_ids.push_back(tab->m_id);
        const TabItem* active = tc->GetActiveTab();
        if(active) start_active_id = active->m_id;
    }

    ~TabStateGuard()
    {
        if(!tc) return;
        std::vector<std::string> to_close;
        for(const TabItem* tab : tc->GetTabs())
        {
            bool was_present = false;
            for(const std::string& id : start_ids)
                if(id == tab->m_id) { was_present = true; break; }
            if(!was_present) to_close.push_back(tab->m_id);
        }
        for(const std::string& id : to_close) tc->RemoveTab(id);
        if(!start_active_id.empty()) tc->SetActiveTab(start_active_id);
        if(ctx) ctx->Yield(3);
    }
};

#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
// Points the trace link store at a scratch file for one test and restores the
// user's own afterwards, so a test never writes their links.
struct ScratchTraceLinks
{
    std::string saved_path;
    explicit ScratchTraceLinks(const std::string& scratch_path)
    : saved_path(TraceLinkStoreTestPeer{ AssistantTraceLinks() }.Path())
    {
        std::error_code ec;
        std::filesystem::remove(scratch_path, ec);
        TraceLinkStoreTestPeer{ AssistantTraceLinks() }.UsePath(scratch_path);
    }
    ~ScratchTraceLinks()
    {
        TraceLinkStoreTestPeer{ AssistantTraceLinks() }.UsePath(saved_path);
    }
};

// Opens the Ask Optiq panel for one test, so it draws and picks the
// conversation for the tab in front, and puts it back as it was.
struct AssistantPanelOpen
{
    bool was_visible;
    AssistantPanelOpen()
    : was_visible(*AssistantPanel::GetInstance()->VisiblePtr())
    {
        *AssistantPanel::GetInstance()->VisiblePtr() = true;
    }
    ~AssistantPanelOpen() { *AssistantPanel::GetInstance()->VisiblePtr() = was_visible; }
};

// Keeps a test's in-memory edits to the assistant settings from outliving it.
struct AssistantSettingsRestore
{
    AssistantSettings saved;
    AssistantSettingsRestore()
    : saved(SettingsManager::GetInstance().GetUserSettings().assistant)
    {}
    ~AssistantSettingsRestore()
    {
        SettingsManager::GetInstance().GetUserSettings().assistant = saved;
    }
};

// Whether Preferences is open on the Assistant page, the only page that draws
// the URL field. Cancels the dialog if it is open at all.
bool
CancelAssistantSettings(ImGuiTestContext* ctx)
{
    ctx->SetRef("//Settings");
    const bool on_assistant_page = ctx->ItemExists("**/##assistant_url");
    if(ctx->ItemExists("**/Cancel"))
    {
        ctx->ItemClick("**/Cancel");
    }
    ctx->SetRef("Main Window");
    return on_assistant_page;
}

bool
AssistantTraceReady(const std::string& project_id)
{
    const AssistantToolContext context = MakeAssistantToolContext(project_id);
    return context.data_provider != nullptr &&
           context.data_provider->GetState() == ProviderState::kReady;
}

// Copies through shared-read streams, which works while SQLite still holds the
// source open; a plain copy_file can hit a sharing violation on Windows.
bool
CopyFileShared(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if(!in || !out)
    {
        return false;
    }
    out << in.rdbuf();
    out.close();
    return !out.fail();
}
#endif
}  // namespace

void RegisterAppTests(ImGuiTestEngine* e)
{
    ImGuiTest* t = nullptr;

    t = IM_REGISTER_TEST(e, "app", "common_file_menu_exists");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ctx->SetRef("Main Window");
        IM_CHECK(ctx->ItemExists("##MenuBar/File"));
    
    };

    t = IM_REGISTER_TEST(e, "app", "common_file_menu_opens");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ctx->SetRef("Main Window");
        ctx->ItemClick("##MenuBar/File");
        IM_CHECK(ctx->ItemExists("//Menu_00/Open"));
        // Close the menu so its popup doesn't intercept clicks in later tests.
        ctx->PopupCloseAll();
    };
    t = IM_REGISTER_TEST(e, "app", "sys_events_view_populates");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        AnalysisView* av = TraceViewTestPeer{*tv}.AnalysisViewPtr();
        IM_CHECK(av != nullptr);
        if (av == nullptr) return;
        EventsView* ev = AnalysisViewTestPeer{*av}.EventsViewPtr();
        IM_CHECK(ev != nullptr);
        if (ev == nullptr) return;

        // A prior run may have left an event selected; the clear is dispatched
        // through EventManager, so yield before asserting the empty baseline.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(3);
        IM_CHECK(EventsViewTestPeer{*ev}.EventItemCount() == 0);

        // Timeline events are canvas-drawn (no widget IDs). Click the screen
        // center of the first rendered event box, captured by the renderer with
        // the geometry it draws/hit-tests with, so the click is window- and
        // trace-independent (no hard-coded sidebar/track offsets).
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);

        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        // Selection is deferred a frame, so move/release with the mouse parked.
        ctx->MouseMoveToPos(event_center);
        ctx->Yield(2);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(3);

        IM_CHECK(EventsViewTestPeer{*ev}.EventItemCount() > 0);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_zoom_hotkey");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        // The W/S zoom hotkeys only fire while the timeline has pseudo-focus,
        // which a mouse-down inside the graph sets. Park the cursor on the first
        // rendered event (its captured center is a point known to be in-graph)
        // and press the mouse to acquire focus.
        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->MouseMoveToPos(event_center);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(2);

        const float zoom_before = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords().z;

        // Zoom in: hotkey is consumed in the timeline's per-frame input handler,
        // so keep the cursor parked in-graph while pressing.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_W);
        ctx->Yield(3);
        const float zoom_in = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords().z;
        IM_CHECK(zoom_in > zoom_before);

        // Zoom out returns toward the starting zoom.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_S);
        ctx->Yield(3);
        const float zoom_out = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords().z;
        IM_CHECK(zoom_out < zoom_in);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_speed_boost_chord_partial_hold_blocks_zoom");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        // Speed Boost bound to Shift+Alt: holding only Shift or only Alt does
        // not activate it, so that lone extra modifier must block W outright.
        HotkeyBindingGuard guard(HotkeyActionId::kSpeedBoost);
        HotkeyManager::GetInstance().SetBinding(
            HotkeyActionId::kSpeedBoost, { ImGuiMod_Shift | ImGuiMod_Alt, ImGuiKey_None });

        // Same pseudo-focus setup as sys_timeline_zoom_hotkey.
        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->MouseMoveToPos(event_center);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(2);

        // Plain W gives the normal-speed zoom step to compare the boost against.
        const float zoom_start = tlv->GetViewCoords().z;
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_W);
        ctx->Yield(3);
        const float zoom_plain = tlv->GetViewCoords().z;
        IM_CHECK(zoom_plain > zoom_start);

        ctx->MouseMoveToPos(event_center);
        ctx->KeyDown(ImGuiMod_Shift);
        ctx->KeyPress(ImGuiKey_W);
        ctx->KeyUp(ImGuiMod_Shift);
        ctx->Yield(3);
        IM_CHECK(tlv->GetViewCoords().z == zoom_plain);

        ctx->MouseMoveToPos(event_center);
        ctx->KeyDown(ImGuiMod_Alt);
        ctx->KeyPress(ImGuiKey_W);
        ctx->KeyUp(ImGuiMod_Alt);
        ctx->Yield(3);
        IM_CHECK(tlv->GetViewCoords().z == zoom_plain);

        // The full chord activates Speed Boost, so W zooms by a larger step.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyDown(ImGuiMod_Shift | ImGuiMod_Alt);
        ctx->KeyPress(ImGuiKey_W);
        ctx->KeyUp(ImGuiMod_Shift | ImGuiMod_Alt);
        ctx->Yield(3);
        const float zoom_boost = tlv->GetViewCoords().z;
        IM_CHECK(zoom_boost / zoom_plain > zoom_plain / zoom_start);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_bookmark_save_restore_hotkey");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        // Ctrl+1 always writes bookmark slot 1, and m_bookmarks is a slot-keyed
        // map, so a re-save overwrites rather than grows it. Clear first so the
        // 0->1 assertion holds on every invocation in a persistent process (the
        // interactive harness reuses one process; headless is fresh each run).
        TraceViewTestPeer{*tv}.ClearBookmarks();
        ctx->Yield(1);
        IM_CHECK(TraceViewTestPeer{*tv}.BookmarkCount() == 0);

        // HandleHotKeys is gated on IsWindowFocused(RootAndChildWindows) for
        // "Main Window". Headless that focus is implicit, but interactively the
        // Test Engine window holds it and the chord is dropped. Focus explicitly,
        // then click an event to land the cursor in-graph.
        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->WindowFocus("Main Window");
        ctx->MouseMoveToPos(event_center);
        ctx->MouseClick(0);
        ctx->Yield(2);

        // Save the current view, then record the coords the bookmark captured.
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_1);
        ctx->Yield(3);
        IM_CHECK(TraceViewTestPeer{*tv}.BookmarkCount() == 1);
        const ViewCoords saved = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords();
        const double saved_span = saved.v_max_x - saved.v_min_x;
        IM_CHECK(saved_span > 0.0);
        if (saved_span <= 0.0) return;

        // Zoom in so the view range changes away from the saved one.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_W);
        ctx->Yield(3);
        const ViewCoords moved = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords();
        IM_CHECK((moved.v_max_x - moved.v_min_x) < saved_span);

        // Restore: bare "1" moves the view back to the saved range. Restore
        // reconstructs zoom/offset from the saved span through a float, so assert
        // within a small relative tolerance rather than exact equality.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_1);
        ctx->Yield(3);
        const ViewCoords restored = TraceViewTestPeer{*tv}.TimelineViewPtr()->GetViewCoords();
        const double tol = saved_span * 0.01;
        IM_CHECK(fabs(restored.v_min_x - saved.v_min_x) < tol);
        IM_CHECK(fabs(restored.v_max_x - saved.v_max_x) < tol);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_event_multi_select");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Start from a clean selection.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(3);
        std::vector<uint64_t> ids;
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.empty());

        // Need two distinct, clickable events in one flame track.
        ctx->Yield(3);
        ImVec2 first(0.0f, 0.0f), second(0.0f, 0.0f);
        bool have_two = TwoEventScreenCenters(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), first, second);
        if (!have_two)
        {
            ctx->LogWarning("SKIP: track lacks two distinct events to multi-select");
            return;
        }

        // Plain click selects the first event.
        ctx->MouseMoveToPos(first);
        ctx->MouseClick(0);
        ctx->Yield(3);
        ids.clear();
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.size() == 1);
        const uint64_t first_id = ids.front();

        // Ctrl+click the second event adds to the selection (multi-select)
        // rather than replacing it. KeyDown holds the modifier the flame track
        // reads via HotkeyManager during click handling.
        ctx->KeyDown(ImGuiMod_Ctrl);
        ctx->MouseMoveToPos(second);
        ctx->MouseClick(0);
        ctx->Yield(3);
        ctx->KeyUp(ImGuiMod_Ctrl);
        ctx->Yield(2);

        ids.clear();
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.size() == 2);

        // The deferred click must see Ctrl on the deselect frame too.
        ctx->KeyDown(ImGuiMod_Ctrl);
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->Yield(3);
        ctx->KeyUp(ImGuiMod_Ctrl);
        ctx->Yield(2);
        ids.clear();
        sel->GetSelectedEvents(ids);
        uint64_t track_id = 0;
        uint64_t anchor   = 0;
        IM_CHECK(ids.size() == 1 && ids.front() == first_id);
        IM_CHECK(sel->GetLastSelectedEvent(track_id, anchor) && anchor == first_id);

        // Leave a clean selection for following tests.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_minimap_toggle_drives_click");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        Minimap* mm = TraceViewTestPeer{*tv}.MinimapPtr();
        IM_CHECK(mm != nullptr);
        if (mm == nullptr) return;

        IM_CHECK(MinimapTestPeer{*mm}.ShowEvents() == true);
        // Counter overlay state before touching events, to confirm the two
        // layers toggle independently (checklist: "Layers independent").
        const bool counters_before = MinimapTestPeer{*mm}.ShowCounters();

        // The ICON_COMPASS toolbar button and the ##events checkbox are both real
        // ImGui widgets nested under unknown layout child-windows. The "**/"
        // wildcard ref locates them past those intermediates by trailing label.
        // The Minimap is a plain Begin("Minimap") window, not a popup, so ref it
        // by title rather than $FOCUSED (which the window does not reliably own).
        ctx->Yield(3);
        ctx->ItemClick("//Main Window/**/\uF273");  // \uF273 = ICON_COMPASS
        ctx->Yield(3);

        ctx->SetRef("//Minimap");
        IM_CHECK(ctx->ItemExists("**/##events"));
        ctx->ItemClick("**/##events");
        ctx->Yield(2);
        IM_CHECK(MinimapTestPeer{*mm}.ShowEvents() == false);
        // Toggling events must not disturb the counter overlay.
        IM_CHECK(MinimapTestPeer{*mm}.ShowCounters() == counters_before);

        // Toggle back to confirm the click is bidirectional.
        ctx->ItemClick("**/##events");
        ctx->Yield(2);
        IM_CHECK(MinimapTestPeer{*mm}.ShowEvents() == true);

        // Close the Minimap popup so it doesn't cover later tests' widgets.
        ctx->ItemClick("//Main Window/**/\uF273");  // \uF273 = ICON_COMPASS
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_view_has_no_tab_bar");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        IM_CHECK(ComputeViewTestPeer{*cv}.KernelDetailsPtr() != nullptr);

        // Kernel Details is the whole compute view: no tab items for it or for
        // Workload Details, which is one of its panels.
        ctx->Yield(3);
        IM_CHECK(!ctx->ItemExists("//Main Window/**/Kernel Details"));
        IM_CHECK(!ctx->ItemExists("//Main Window/**/Workload Details"));
    };

    t = IM_REGISTER_TEST(e, "app", "compute_view_empty_model_queues_error_dialog");
    t->TestFunc = [](ImGuiTestContext*)
    {
        ComputeView empty_view;
        empty_view.CreateView();

        ComputeViewTestPeer peer{empty_view};
        IM_CHECK(peer.KernelDetailsPtr() == nullptr);
        IM_CHECK(peer.ComputeSelectionPtr() == nullptr);
        IM_CHECK(peer.PopupPending());
        IM_CHECK(peer.PopupTitle() == "Invalid Compute Database");
        IM_CHECK(peer.PopupMessage().find("no compute workloads") != std::string::npos);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_view_workload_without_kernel_queues_dialog");
    t->TestFunc = [](ImGuiTestContext*)
    {
        ComputeView empty_view;
        WorkloadInfo workload{};
        workload.id   = 1;
        workload.name = "Empty workload";
        empty_view.GetDataProvider()->ComputeModel().AddWorkload(workload);
        empty_view.CreateView();

        ComputeViewTestPeer peer{empty_view};
        IM_CHECK(peer.KernelDetailsPtr() == nullptr);
        IM_CHECK(peer.ComputeSelectionPtr() == nullptr);
        IM_CHECK(peer.PopupPending());
        IM_CHECK(peer.PopupTitle() == "Invalid Compute Database");
        IM_CHECK(peer.PopupMessage().find("none of them contains kernel data") !=
                 std::string::npos);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_workload_details_populates");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeWorkloadView* wv = ComputeKernelDetailsViewTestPeer{*kd}.WorkloadViewPtr();
        IM_CHECK(wv != nullptr);
        if (wv == nullptr) return;
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Trace-level metadata is loaded with the trace, independent of the workload.
        const AnalysisInfo& analysis_info =
            cv->GetDataProvider()->ComputeModel().GetAnalysisInfo();
        IM_CHECK(!analysis_info.profiler_version.empty());
        IM_CHECK(!analysis_info.schema_version.empty());

        // m_workload_info fills when the panel renders, so give it the grid's
        // fourth box.
        ComputePanelsGuard panels_guard{ cv };
        panels_guard.Layout().slots[3] =
            static_cast<int32_t>(ComputePane::kWorkloadDetails);
        ctx->Yield(3);

        ComputeWorkloadViewTestPeer peer{*wv};
        IM_CHECK(peer.WorkloadInfoPtr() != nullptr);
        if (peer.WorkloadInfoPtr() == nullptr) return;
        IM_CHECK(peer.WorkloadInfoPtr()->id == sel->GetSelectedWorkload());

        // Both panels fill only when the render gate passes: 2 cols, non-empty.
        IM_CHECK(peer.SystemInfoCols() == 2);
        IM_CHECK(peer.SystemInfoRows() > 0);
        IM_CHECK(peer.ProfilingConfigCols() == 2);
        IM_CHECK(peer.ProfilingConfigRows() > 0);

        // Selecting a kernel of another workload shows that workload.
        const ComputeDataModel& model = cv->GetDataProvider()->ComputeModel();
        const WorkloadInfo*     other = nullptr;
        for (const WorkloadInfo* w : model.GetWorkloadList())
        {
            if (w && w->id != sel->GetSelectedWorkload() && !w->ordered_kernels.empty())
            {
                other = w;
                break;
            }
        }
        if (other == nullptr)
        {
            ctx->LogWarning("SKIP (partial): the database has one workload with kernels");
            return;
        }
        struct SelectionGuard
        {
            ComputeSelection& sel;
            uint32_t          workload;
            uint32_t          kernel;
            ~SelectionGuard() { sel.Select(workload, kernel); }
        } selection_guard{ *sel, sel->GetSelectedWorkload(), sel->GetSelectedKernel() };
        sel->Select(other->id, other->ordered_kernels.front()->id);
        ctx->Yield(3);
        IM_CHECK(peer.WorkloadInfoPtr() != nullptr);
        if (peer.WorkloadInfoPtr() == nullptr) return;
        IM_CHECK(peer.WorkloadInfoPtr()->id == other->id);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_workload_auto_selected");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Loading a compute profile auto-selects the first workload, which
        // cascades to selecting that workload's first kernel. Both selection
        // ids must therefore be valid (not the INVALID sentinel) once loaded.
        ctx->Yield(3);
        IM_CHECK(sel->GetSelectedWorkload() != ComputeSelection::INVALID_SELECTION_ID);
        IM_CHECK(sel->GetSelectedKernel() != ComputeSelection::INVALID_SELECTION_ID);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_inline_compare_computes_delta");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;

        // Comparing is part of Kernel Details.
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputeTableView* tbl = kd_peer.TableViewPtr();
        IM_CHECK(tbl != nullptr);
        if (tbl == nullptr) return;
        ComputeTableViewTestPeer table_peer{*tbl};
        if (!table_peer.HasAvailableMetrics())
        {
            ctx->LogWarning("SKIP: the database has no metric tables");
            return;
        }

        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const uint32_t workload        = sel->GetSelectedWorkload();
        const uint32_t baseline_kernel = sel->GetSelectedKernel();
        IM_CHECK(workload != ComputeSelection::INVALID_SELECTION_ID);
        IM_CHECK(baseline_kernel != ComputeSelection::INVALID_SELECTION_ID);

        // B: any other kernel, preferring A's own workload.
        uint32_t target_workload = ComputeSelection::INVALID_SELECTION_ID;
        uint32_t target_kernel   = ComputeSelection::INVALID_SELECTION_ID;
        std::vector<const WorkloadInfo*> workloads =
            cv->GetDataProvider()->ComputeModel().GetWorkloadList();
        std::stable_partition(workloads.begin(), workloads.end(),
                              [workload](const WorkloadInfo* w) { return w && w->id == workload; });
        for (const WorkloadInfo* w : workloads)
        {
            if (w == nullptr) continue;
            for (const KernelInfo* k : cv->GetDataProvider()->ComputeModel().GetKernelInfoList(w->id))
            {
                if (k && !(w->id == workload && k->id == baseline_kernel))
                {
                    target_workload = w->id;
                    target_kernel   = k->id;
                    break;
                }
            }
            if (target_kernel != ComputeSelection::INVALID_SELECTION_ID) break;
        }
        if (target_kernel == ComputeSelection::INVALID_SELECTION_ID)
        {
            ctx->LogWarning("SKIP: the database has only one kernel");
            return;
        }

        CompareGuard       compare_guard{ kd_peer };
        ComputePanelsGuard panels_guard{ cv };
        ctx->Yield(3);

        kd_peer.CompareWith(target_workload, target_kernel);
        ctx->Yield(2);
        IM_CHECK(kd_peer.IsComparing());
        IM_CHECK(kd_peer.CompareWorkloadId() == target_workload);
        IM_CHECK(kd_peer.CompareKernelId() == target_kernel);
        IM_CHECK(table_peer.IsComparing());

        WaitForCompareDeltas(ctx, table_peer);
        IM_CHECK(table_peer.DeltaPctCellCount() > 0);

        // "Send metric to kernel details" sends a compare column's value ("Avg"),
        // which the kernel table can query, never its header ("Avg A").
        size_t value_columns = 0;
        IM_CHECK_EQ(table_peer.CompareColumnsSendingHeader(value_columns), (size_t)0);
        IM_CHECK(value_columns > 0);

        // A rebuild (a compare option change, a fetch landing) refills the
        // tables in place, so their ImGui ids and scroll positions stay.
        const std::map<uint64_t, const MetricTable*> widgets = table_peer.TableWidgets();
        table_peer.RebuildTables();
        IM_CHECK(table_peer.TableWidgets() == widgets);
        IM_CHECK(table_peer.DeltaPctCellCount() > 0);

        // The roofline plots A and B from the first frames on.
        Roofline* roofline = kd_peer.RooflinePtr();
        IM_CHECK(roofline != nullptr);
        if (roofline == nullptr) return;
        RooflineTestPeer roof_peer{*roofline};
        IM_CHECK(roof_peer.IsCompareMode());
        IM_CHECK(roof_peer.HasSecondaryKernel());
        const ComputeDataModel& model = cv->GetDataProvider()->ComputeModel();
        const KernelInfo* a_info = model.GetKernelInfo(workload, baseline_kernel);
        const KernelInfo* b_info = model.GetKernelInfo(target_workload, target_kernel);
        if (a_info && !a_info->roofline.intensities.empty())
            IM_CHECK(roof_peer.PlottedIntensities(false) > 0);
        if (b_info && !b_info->roofline.intensities.empty())
            IM_CHECK(roof_peer.PlottedIntensities(true) > 0);
        ctx->Yield(5);
        CaptureForReview(ctx, "compare_same_workload");

        // Selecting B as A swaps them instead of comparing a kernel with itself.
        if (target_workload == workload)
        {
            sel->SelectKernel(target_kernel);
            ctx->Yield(3);
            IM_CHECK(kd_peer.CompareKernelId() == baseline_kernel);
            sel->SelectKernel(baseline_kernel);
            ctx->Yield(3);
            IM_CHECK(kd_peer.CompareKernelId() == target_kernel);
        }

        // Stopping drops B from every table and the roofline.
        kd_peer.StopCompare();
        ctx->Yield(2);
        IM_CHECK(!kd_peer.IsComparing());
        IM_CHECK(!table_peer.IsComparing());
        IM_CHECK(table_peer.DeltaPctCellCount() == 0);
        IM_CHECK(!roof_peer.IsCompareMode());
    };

    t = IM_REGISTER_TEST(e, "app", "compute_roofline_keeps_zoom_in_another_box");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        Roofline* roofline = ComputeKernelDetailsViewTestPeer{*kd}.RooflinePtr();
        IM_CHECK(roofline != nullptr);
        if (roofline == nullptr) return;

        ComputePanelsGuard panels_guard{ cv };  // every panel in a box
        ctx->Yield(10);

        ImPlotContext* plots   = ImPlot::GetCurrentContext();
        const ImGuiID  plot_id = ImHashStr("plot", 0, RooflineTestPeer{*roofline}.PlotIdSeed());
        ImPlotPlot*    plot    = plots ? plots->Plots.GetByKey(plot_id) : nullptr;
        if (plot == nullptr)
        {
            ctx->LogWarning("SKIP: the selected kernel has no roofline to plot");
            return;
        }
        const ImPlotRange box_x = plot->Axes[ImAxis_X1].Range;
        const ImPlotRange box_y = plot->Axes[ImAxis_Y1].Range;
        const float       box_w = plot->FrameRect.GetWidth();
        CaptureForReview(ctx, "roofline_in_box");

        // The roofline alone, in the one box of the Single layout.
        ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = panels_guard.Layout();
        std::swap(layout.slots[0], layout.slots[static_cast<int32_t>(ComputePane::kRoofline)]);
        layout.layout_template = static_cast<int32_t>(ComputeLayoutTemplate::kSingle);
        ctx->Yield(10);
        CaptureForReview(ctx, "roofline_single_box");

        // The same plot, drawn bigger, showing the same range.
        plot = plots->Plots.GetByKey(plot_id);
        IM_CHECK(plot != nullptr);
        if (plot == nullptr) return;
        auto same = [](double a, double b) {
            return std::fabs(a - b) <= 1e-9 * std::max(1.0, std::fabs(a));
        };
        IM_CHECK(plot->FrameRect.GetWidth() > box_w);
        IM_CHECK(same(plot->Axes[ImAxis_X1].Range.Min, box_x.Min));
        IM_CHECK(same(plot->Axes[ImAxis_X1].Range.Max, box_x.Max));
        IM_CHECK(same(plot->Axes[ImAxis_Y1].Range.Min, box_y.Min));
        IM_CHECK(same(plot->Axes[ImAxis_Y1].Range.Max, box_y.Max));
    };

    // An infinite value has no difference: N/A, never "nan%" or "inf%".
    t = IM_REGISTER_TEST(e, "app", "compute_inline_compare_infinite_value");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };
        if (panels_guard.kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*panels_guard.kd};
        ComputeTableView* tbl = kd_peer.TableViewPtr();
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(tbl != nullptr);
        IM_CHECK(sel != nullptr);
        if (tbl == nullptr || sel == nullptr) return;
        ComputeTableViewTestPeer table_peer{*tbl};
        if (!table_peer.HasAvailableMetrics())
        {
            ctx->LogWarning("SKIP: the database has no metric tables");
            return;
        }
        CompareGuard  compare_guard{ kd_peer };
        size_t        infinite_values = 0;
        size_t        bad_differences = 0;
        constexpr int MAX_KERNELS     = 10;
        int           compared        = 0;
        for (const KernelInfo* kernel : cv->GetDataProvider()->ComputeModel().GetKernelInfoList(
                 sel->GetSelectedWorkload()))
        {
            if (kernel->id == sel->GetSelectedKernel() || compared == MAX_KERNELS) continue;
            compared++;
            kd_peer.CompareWith(sel->GetSelectedWorkload(), kernel->id);
            WaitForCompareDeltas(ctx, table_peer);
            for (const auto& table : table_peer.TableWidgets())
            {
                const MetricTableTestPeer cells{ *table.second };
                infinite_values += cells.CellsContaining("inf");
                bad_differences += cells.CellsContaining("nan") + cells.CellsContaining("+inf") +
                                   cells.CellsContaining("inf%");
            }
        }
        if (infinite_values == 0) ctx->LogWarning("SKIP: no kernel has an infinite metric");
        IM_CHECK_EQ(bad_differences, (size_t)0);
    };

    // Picking another B must not leave the previous B's differences on the chart.
    t = IM_REGISTER_TEST(e, "app", "compute_memory_chart_drops_previous_target");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };
        if (panels_guard.kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*panels_guard.kd};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const uint32_t        workload = sel->GetSelectedWorkload();
        std::vector<uint32_t> targets;
        for (const KernelInfo* kernel :
             cv->GetDataProvider()->ComputeModel().GetKernelInfoList(workload))
        {
            if (kernel->id != sel->GetSelectedKernel()) targets.push_back(kernel->id);
        }
        if (targets.size() < 2)
        {
            ctx->LogWarning("SKIP: needs three kernels");
            return;
        }
        CompareGuard compare_guard{ kd_peer };
        kd_peer.CompareWith(workload, targets[0]);
        kd_peer.ShowMemoryChartSide(CompareSide::kDelta);
        auto wait_values = [&]() {
            for (int i = 0; i < 300 && !kd_peer.MemoryChartHasValues(); i++) ctx->Yield(2);
            return kd_peer.MemoryChartHasValues();
        };
        if (!kd_peer.MemoryChartShowsDelta() || !wait_values())
        {
            ctx->LogWarning("SKIP: no B - A in the memory chart");
            return;
        }
        ctx->Yield(10);
        kd_peer.CompareWith(workload, targets[1]);
        IM_CHECK(!kd_peer.MemoryChartHasValues());  // Before the new B's values land.
        IM_CHECK(wait_values());
    };

    t = IM_REGISTER_TEST(e, "app", "compute_layout_preset_round_trip");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputePanelsGuard               panels_guard{ cv };

        // A layout unlike the default: grid, boxes swapped, the kernel rail hidden
        // in table mode, above the panels. Boxes get panels as they render.
        ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = kd_peer.Layout();
        std::swap(layout.slots[0], layout.slots[1]);
        std::swap(layout.slots[2], layout.slots[3]);
        layout.show_kernel_list = false;
        layout.kernel_table_top = true;
        ctx->Yield(2);
        const ComputeKernelDetailsViewTestPeer::LayoutSettings saved = layout;
        jt::Json json;
        IM_CHECK(kd_peer.LayoutPreset().ToJson(json));

        kd_peer.LayoutPreset().Reset();
        ctx->Yield(2);
        const bool reset_to_default =
            layout.layout_template != saved.layout_template && layout.show_kernel_list;

        IM_CHECK(kd_peer.LayoutPreset().FromJson(json));
        ctx->Yield(2);
        bool slots_restored = true;
        for (int32_t slot = 0; slot < COMPUTE_LAYOUT_MAX_SLOTS; ++slot)
        {
            slots_restored = slots_restored && layout.slots[slot] == saved.slots[slot];
        }
        IM_CHECK(reset_to_default);
        IM_CHECK(layout.layout_template == saved.layout_template);
        IM_CHECK(slots_restored);
        IM_CHECK(layout.show_kernel_list == saved.show_kernel_list);
        IM_CHECK(layout.kernel_list_table == saved.kernel_list_table);
        IM_CHECK(layout.kernel_table_top == saved.kernel_table_top);
    };

    // A preset file can name a panel twice; drawing one twice in a frame breaks it.
    t = IM_REGISTER_TEST(e, "app", "compute_layout_preset_repeated_panel");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // 2 x 2 grid
        if (panels_guard.kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*panels_guard.kd};
        ctx->Yield(2);

        jt::Json json;
        IM_CHECK(kd_peer.LayoutPreset().ToJson(json));
        IM_CHECK(json.contains("slots"));
        const int32_t repeated[COMPUTE_LAYOUT_MAX_SLOTS] = { 1, 1, 0, 1 };
        for (int32_t slot = 0; slot < COMPUTE_LAYOUT_MAX_SLOTS; ++slot)
            json["slots"][static_cast<size_t>(slot)] = repeated[slot];
        IM_CHECK(kd_peer.LayoutPreset().FromJson(json));

        const ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = kd_peer.Layout();
        const std::set<int32_t> panels(std::begin(layout.slots), std::end(layout.slots));
        ctx->Yield(2);
        IM_CHECK_EQ(layout.slots[0], 1);
        IM_CHECK_EQ(layout.slots[2], 0);
        IM_CHECK_EQ(static_cast<int32_t>(panels.size()), COMPUTE_LAYOUT_MAX_SLOTS);
        IM_CHECK(*panels.begin() >= 0);
        IM_CHECK(*panels.rbegin() < static_cast<int32_t>(ComputePane::kCount));
    };

    // Hiding or moving the kernel rail keeps the box sizes; a reset restores them.
    t = IM_REGISTER_TEST(e, "app", "compute_layout_keeps_split_sizes_when_rail_changes");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // 2 x 2 grid, table rail shown
        if (panels_guard.kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer                  kd_peer{*panels_guard.kd};
        ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = kd_peer.Layout();
        layout.kernel_table_top = false;
        ctx->Yield(2);

        constexpr float DRAGGED = 0.6f;
        IM_CHECK(kd_peer.WorkspaceSplit() != nullptr);
        if (kd_peer.WorkspaceSplit() == nullptr) return;
        kd_peer.WorkspaceSplit()->SetSplit(DRAGGED);
        auto split_after_yield = [&]() {
            ctx->Yield(2);
            return kd_peer.WorkspaceSplit()->GetSplit();
        };
        layout.show_kernel_list = false;
        IM_CHECK_EQ(split_after_yield(), DRAGGED);
        layout.show_kernel_list = true;
        IM_CHECK_EQ(split_after_yield(), DRAGGED);
        layout.kernel_table_top = true;
        IM_CHECK_EQ(split_after_yield(), DRAGGED);
        layout.kernel_table_top = false;
        IM_CHECK_EQ(split_after_yield(), DRAGGED);

        // The default template already shows, so only the sizes are left to reset.
        kd_peer.LayoutPreset().Reset();
        const float default_split = split_after_yield();
        kd_peer.WorkspaceSplit()->SetSplit(DRAGGED);
        kd_peer.LayoutPreset().Reset();
        IM_CHECK_EQ(split_after_yield(), default_split);
        IM_CHECK_NE(default_split, DRAGGED);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_presets_reject_malformed_json");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputeTableView* tbl = kd_peer.TableViewPtr();
        IM_CHECK(tbl != nullptr);
        if (tbl == nullptr) return;
        ComputeTableViewTestPeer table_peer{*tbl};

        ComputePanelsGuard panels_guard{ cv };
        jt::Json saved_table_json;
        IM_CHECK(table_peer.TablePreset().ToJson(saved_table_json));
        struct TablePresetGuard
        {
            PresetComponent& preset;
            jt::Json&        saved;
            ~TablePresetGuard() { preset.FromJson(saved); }
        } table_guard{ table_peer.TablePreset(), saved_table_json };

        // --- ComputeKernelDetailsView::Preset::FromJson ---
        ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = kd_peer.Layout();
        const ComputeKernelDetailsViewTestPeer::LayoutSettings orig_layout = layout;
        auto layout_unchanged = [&]() {
            if (layout.layout_template != orig_layout.layout_template ||
                layout.show_kernel_list != orig_layout.show_kernel_list ||
                layout.kernel_list_table != orig_layout.kernel_list_table ||
                layout.kernel_table_top != orig_layout.kernel_table_top)
                return false;
            for (int32_t i = 0; i < COMPUTE_LAYOUT_MAX_SLOTS; ++i)
            {
                if (layout.slots[i] != orig_layout.slots[i]) return false;
            }
            return true;
        };

        {
            jt::Json bad = 42;
            IM_CHECK(!kd_peer.LayoutPreset().FromJson(bad));
            IM_CHECK(layout_unchanged());
        }
        {
            // Valid template + invalid non-array slots must not partially mutate.
            jt::Json bad;
            bad["template"] = static_cast<int32_t>(ComputeLayoutTemplate::kSingle);
            bad["slots"]    = "not_an_array";
            IM_CHECK(!kd_peer.LayoutPreset().FromJson(bad));
            IM_CHECK(layout_unchanged());
        }
        {
            // Valid template + wrong-typed slot entry must not partially mutate.
            jt::Json bad;
            bad["template"] = static_cast<int32_t>(ComputeLayoutTemplate::kSingle);
            bad["slots"][0] = 0;
            bad["slots"][1] = "bad";
            IM_CHECK(!kd_peer.LayoutPreset().FromJson(bad));
            IM_CHECK(layout_unchanged());
        }
        {
            // Valid layout keys + wrong-typed pane key must not mutate layout.
            jt::Json bad;
            bad["template"]         = static_cast<int32_t>(ComputeLayoutTemplate::kSingle);
            bad["kernel_list"]      = false;
            bad["fit_memory_chart"] = "yes";
            IM_CHECK(!kd_peer.LayoutPreset().FromJson(bad));
            IM_CHECK(layout_unchanged());
        }

        // --- ComputeTableView::Preset::FromJson ---
        jt::Json valid_table;
        valid_table["pins"][0]["id"][0] = 2;
        valid_table["pins"][0]["id"][1] = 1;
        valid_table["pins"][0]["id"][2] = 0;
        valid_table["tables"][0][0]     = 2;
        valid_table["tables"][0][1]     = 1;
        valid_table["tables"][1][0]     = 5;
        valid_table["tables"][1][1]     = 2;
        valid_table["compare_columns"][0] = true;
        valid_table["compare_columns"][1] = false;
        valid_table["compare_columns"][2] = true;
        valid_table["compare_columns"][3] = false;
        valid_table["compare_unmatched"]  = false;
        valid_table["compare_highlight"]  = 12.5;
        IM_CHECK(table_peer.TablePreset().FromJson(valid_table));

        const std::set<MetricId>   orig_pins    = table_peer.Pins();
        const std::set<uint64_t>   orig_tables  = table_peer.EnabledTables();
        const MetricCompareOptions orig_compare = table_peer.CompareOptions();
        auto table_unchanged = [&]() {
            return table_peer.Pins() == orig_pins &&
                   table_peer.EnabledTables() == orig_tables &&
                   table_peer.CompareOptions().columns == orig_compare.columns &&
                   table_peer.CompareOptions().show_unmatched == orig_compare.show_unmatched &&
                   table_peer.CompareOptions().highlight_pct == orig_compare.highlight_pct;
        };

        {
            jt::Json bad = "not_an_object";
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
        {
            // Valid pins + malformed tables must not wipe existing pins/tables/compare.
            jt::Json bad;
            bad["pins"].setArray();
            bad["tables"] = "not_an_array";
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
        {
            // Out-of-range uint32_t IDs must be rejected without mutating state.
            jt::Json bad;
            bad["pins"].setArray();
            bad["tables"][0][0] = -1;
            bad["tables"][0][1] = 1;
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
        {
            jt::Json bad;
            bad["pins"][0]["id"][0] = 5000000000LL;
            bad["pins"][0]["id"][1] = 1;
            bad["pins"][0]["id"][2] = 0;
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
        {
            // All-false compare_columns must be rejected without mutating state.
            jt::Json bad = valid_table;
            bad["compare_columns"][0] = false;
            bad["compare_columns"][1] = false;
            bad["compare_columns"][2] = false;
            bad["compare_columns"][3] = false;
            bad["compare_highlight"]  = 50.0;
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
        {
            // Out-of-range / non-finite compare_highlight must be rejected.
            jt::Json bad = valid_table;
            bad["compare_highlight"] = 150.0;
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());

            bad["compare_highlight"] = -1.0;
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());

            bad["compare_highlight"] = std::numeric_limits<double>::infinity();
            IM_CHECK(!table_peer.TablePreset().FromJson(bad));
            IM_CHECK(table_unchanged());
        }
    };

    t = IM_REGISTER_TEST(e, "app", "compute_pane_title_drag_swaps_boxes");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // 2 x 2 grid
        if (panels_guard.kd == nullptr) return;
        // The floating Summary window would sit over the boxes.
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = false;
        ctx->Yield(10);

        // The boxes' cards, top-left first.
        ImGuiContext&             g = *ImGui::GetCurrentContext();
        std::vector<ImGuiWindow*> cards;
        for (ImGuiWindow* window : g.Windows)
        {
            if (window->WasActive && strstr(window->Name, "/pane_card_"))
                cards.push_back(window);
        }
        std::sort(cards.begin(), cards.end(), [](ImGuiWindow* a, ImGuiWindow* b) {
            return a->Pos.y != b->Pos.y ? a->Pos.y < b->Pos.y : a->Pos.x < b->Pos.x;
        });
        IM_CHECK(cards.size() >= 2);
        if (cards.size() < 2) return;

        ComputeKernelDetailsViewTestPeer::LayoutSettings& layout = panels_guard.Layout();
        const int32_t first  = layout.slots[0];
        const int32_t second = layout.slots[1];
        // Drag the first box's title onto the second box.
        const ImVec2 title(cards[0]->Pos.x + ImGui::GetStyle().WindowPadding.x +
                               ImGui::GetFontSize(),
                           cards[0]->Pos.y + ImGui::GetStyle().WindowPadding.y +
                               ImGui::GetFrameHeight() * 0.5f);
        ctx->MouseMoveToPos(title);
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(cards[1]->Rect().GetCenter());
        ctx->Yield(2);
        const bool dragging = g.DragDropActive;
        CaptureForReview(ctx, "pane_drag_over_box");
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(3);

        IM_CHECK(dragging);
        IM_CHECK(layout.slots[0] == second);
        IM_CHECK(layout.slots[1] == first);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_inline_compare_across_workloads");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const ComputeDataModel& model = cv->GetDataProvider()->ComputeModel();
        const uint32_t workload        = sel->GetSelectedWorkload();
        const uint32_t baseline_kernel = sel->GetSelectedKernel();

        // B: the busiest kernel of another workload.
        const WorkloadInfo* other = nullptr;
        for (const WorkloadInfo* w : model.GetWorkloadList())
        {
            if (w && w->id != workload && !w->kernels.empty()) { other = w; break; }
        }
        if (other == nullptr)
        {
            ctx->LogWarning("SKIP: the database has one workload with kernels");
            return;
        }
        const uint32_t target_kernel = other->ordered_kernels.front()->id;

        CompareGuard       compare_guard{ kd_peer };
        ComputePanelsGuard panels_guard{ cv };
        ctx->Yield(3);

        kd_peer.CompareWith(other->id, target_kernel);
        ctx->Yield(3);
        IM_CHECK(kd_peer.IsComparing());
        IM_CHECK(kd_peer.CompareWorkloadId() == other->id);
        IM_CHECK(kd_peer.CompareKernelId() == target_kernel);

        // B - A only between workloads of one GPU architecture.
        const bool same_arch =
            ComputeMemoryChartView::WorkloadArch(model.GetWorkload(workload)) ==
            ComputeMemoryChartView::WorkloadArch(other);
        IM_CHECK(kd_peer.DeltaAvailable() == same_arch);
        if (!same_arch) IM_CHECK(!kd_peer.MemoryChartShowsDelta());

        // The roofline plots B from the other workload.
        Roofline* roofline = kd_peer.RooflinePtr();
        IM_CHECK(roofline != nullptr);
        if (roofline == nullptr) return;
        RooflineTestPeer roof_peer{*roofline};
        IM_CHECK(roof_peer.IsCompareMode());
        IM_CHECK(roof_peer.HasSecondaryKernel());
        const KernelInfo* b_info = model.GetKernelInfo(other->id, target_kernel);
        if (b_info && !b_info->roofline.intensities.empty())
            IM_CHECK(roof_peer.PlottedIntensities(true) > 0);

        // Metric tables fetch B from its own workload.
        ComputeTableView* tbl = kd_peer.TableViewPtr();
        IM_CHECK(tbl != nullptr);
        if (tbl == nullptr) return;
        ComputeTableViewTestPeer table_peer{*tbl};
        if (table_peer.HasAvailableMetrics())
        {
            WaitForCompareDeltas(ctx, table_peer);
            IM_CHECK(table_peer.DeltaPctCellCount() > 0);
        }
        ctx->Yield(5);
        CaptureForReview(ctx, "compare_across_workloads");
        // The kernel list, the rail's default, and B's own memory chart.
        kd_peer.SetKernelRailTable(false);
        kd_peer.ShowMemoryChartSide(CompareSide::kB);
        for (int i = 0; i < 20; i++) ctx->Yield(2);
        CaptureForReview(ctx, "compare_across_list_b_chart");
        kd_peer.ShowMemoryChartSide(CompareSide::kA);
        kd_peer.SetKernelRailTable(true);

        // Another A of A's workload keeps B unless B's workload has a namesake.
        uint32_t other_a = ComputeSelection::INVALID_SELECTION_ID;
        for (const KernelInfo* k : model.GetKernelInfoList(workload))
        {
            if (k && k->id != baseline_kernel) { other_a = k->id; break; }
        }
        if (other_a != ComputeSelection::INVALID_SELECTION_ID)
        {
            const KernelInfo* a_next = model.GetKernelInfo(workload, other_a);
            uint32_t expected = target_kernel;
            for (const KernelInfo* k : model.GetKernelInfoList(other->id))
            {
                if (k && a_next && k->name == a_next->name) { expected = k->id; break; }
            }
            sel->SelectKernel(other_a);
            ctx->Yield(3);
            IM_CHECK(kd_peer.CompareWorkloadId() == other->id);
            IM_CHECK(kd_peer.CompareKernelId() == expected);
            sel->SelectKernel(baseline_kernel);
            ctx->Yield(3);
        }
    };

    t = IM_REGISTER_TEST(e, "app", "compute_metric_table_header_sticks_while_rows_show");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // Metric Tables in a box
        if (panels_guard.kd == nullptr) return;
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = false;
        ComputeTableView* tbl = ComputeKernelDetailsViewTestPeer{*panels_guard.kd}.TableViewPtr();
        IM_CHECK(tbl != nullptr);
        if (tbl == nullptr) return;
        ComputeTableViewTestPeer peer{*tbl};
        if (!peer.HasAvailableMetrics())
        {
            ctx->LogWarning("SKIP: the database has no metric tables");
            return;
        }
        for (int i = 0; i < 300 && peer.TableWidgets().empty(); i++) ctx->Yield(2);
        const std::set<MetricId> pins_before = peer.Pins();
        std::vector<uint64_t>    shown_before;
        for (const auto& table : peer.TableWidgets())
        {
            if (peer.IsTableShown(table.first)) shown_before.push_back(table.first);
            peer.ShowTable(table.first, true);
        }
        ctx->Yield(5);

        ImGuiContext& g      = *ImGui::GetCurrentContext();
        ImGuiWindow*  scroll = nullptr;
        for (ImGuiWindow* window : g.Windows)
        {
            if (window->WasActive && strstr(window->Name, "/metric_tables_scroll_"))
                scroll = window;
        }
        IM_CHECK(scroll != nullptr);
        if (scroll == nullptr) return;
        auto any_sticky = [&]() {
            for (const auto& table : peer.TableWidgets())
            {
                if (MetricTableTestPeer{ *table.second }.StickyHeaderShown()) return true;
            }
            return false;
        };

        // At the top nothing sticks; scrolled into a table, its header does.
        ImGui::SetScrollY(scroll, 0.0f);
        ctx->Yield(3);
        const bool none_at_top = !any_sticky();
        bool       stuck       = false;
        constexpr int STEPS    = 40;
        for (int step = 1; step <= STEPS && !stuck; step++)
        {
            ImGui::SetScrollY(scroll, scroll->ScrollMax.y * static_cast<float>(step) / STEPS);
            ctx->Yield(2);
            stuck = any_sticky();
        }
        CaptureForReview(ctx, "metric_table_sticky_header");

        // The rows under the stuck header take no clicks; the ones below it do.
        bool pinned_through = false;
        bool menu_through   = false;
        bool pinned_below   = false;
        for (const auto& table : peer.TableWidgets())
        {
            const MetricTableTestPeer table_peer{ *table.second };
            if (!stuck || !table_peer.StickyHeaderShown()) continue;
            const ImVec2             min     = table_peer.StickyMin();
            const ImVec2             max     = table_peer.StickyMax();
            const std::vector<float> columns = table_peer.StickyColumnX();
            IM_CHECK(columns.size() >= 2);
            if (columns.size() < 2) break;
            constexpr float INSET = 4.0f;
            const size_t    pins  = peer.PinnedCount();
            for (float y = min.y + INSET; y < max.y - 1.0f && !pinned_through; y += INSET)
            {
                ctx->MouseMoveToPos(ImVec2(columns[0] + INSET, y));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->Yield(2);
                pinned_through = peer.PinnedCount() != pins;
                for (size_t column = 1; column < columns.size() && !menu_through; column++)
                {
                    ctx->MouseMoveToPos(ImVec2(columns[column] + INSET, y));
                    ctx->MouseClick(ImGuiMouseButton_Right);
                    ctx->Yield(2);
                    menu_through = g.OpenPopupStack.Size > 0;
                    ctx->PopupCloseAll();
                }
            }
            const float row_h = max.y - min.y;
            for (float y = max.y + INSET; y < max.y + row_h * 2.0f && !pinned_through &&
                                          !pinned_below; y += INSET)
            {
                ctx->MouseMoveToPos(ImVec2(columns[0] + INSET, y));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->Yield(2);
                pinned_below = peer.PinnedCount() != pins;
            }
            break;
        }
        while (peer.PinnedCount() > pins_before.size())
        {
            peer.Unpin(peer.FirstPinnedNotIn(pins_before));
        }
        peer.RebuildTables();

        for (const auto& table : peer.TableWidgets())
        {
            peer.ShowTable(table.first, std::find(shown_before.begin(), shown_before.end(),
                                                  table.first) != shown_before.end());
        }
        ImGui::SetScrollY(scroll, 0.0f);
        ctx->Yield(2);

        IM_CHECK(none_at_top);
        IM_CHECK(stuck);
        IM_CHECK(!pinned_through);
        IM_CHECK(!menu_through);
        IM_CHECK(pinned_below);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_table_view_pin_persists_across_kernel_switch");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;

        // Metric tables are a pane of Kernel Details.
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeTableView* tbl = ComputeKernelDetailsViewTestPeer{*kd}.TableViewPtr();
        IM_CHECK(tbl != nullptr);
        if (tbl == nullptr) return;
        ComputeTableViewTestPeer peer{*tbl};
        if (!peer.HasAvailableMetrics())
        {
            ctx->LogWarning("SKIP: the database has no metric tables");
            return;
        }

        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const uint32_t workload = sel->GetSelectedWorkload();
        const uint32_t baseline_kernel = sel->GetSelectedKernel();
        IM_CHECK(workload != ComputeSelection::INVALID_SELECTION_ID);
        IM_CHECK(baseline_kernel != ComputeSelection::INVALID_SELECTION_ID);

        std::vector<const KernelInfo*> kernels =
            cv->GetDataProvider()->ComputeModel().GetKernelInfoList(workload);
        if (kernels.size() < 2)
        {
            ctx->LogWarning("SKIP: workload has fewer than two kernels to switch between");
            return;
        }

        // Tables are hidden until turned on; show the workload's first one so its
        // rows (and pin checkboxes) render. The guards restore the shown-table and
        // pane settings on every exit, since IM_CHECK returns early on failure.
        const WorkloadInfo* info = cv->GetDataProvider()->ComputeModel().GetWorkload(workload);
        IM_CHECK(info != nullptr);
        if (info == nullptr) return;
        if (info->available_metrics.ordered_categories.empty() ||
            info->available_metrics.ordered_categories[0]->ordered_tables.empty())
        {
            ctx->LogWarning("SKIP: workload has no metric tables");
            return;
        }
        const AvailableMetrics::Category* first_category =
            info->available_metrics.ordered_categories[0];
        const uint64_t table_key =
            MetricId::GetTableKey(first_category->id, first_category->ordered_tables[0]->id);
        struct ShownTableGuard
        {
            ComputeTableViewTestPeer& peer;
            uint64_t                  key;
            bool                      prev;
            ~ShownTableGuard() { peer.ShowTable(key, prev); }
        } shown_table_guard{ peer, table_key, peer.IsTableShown(table_key) };
        ComputePanelsGuard panels_guard{ cv };
        peer.ShowTable(table_key, true);

        ctx->Yield(3);
        for (int i = 0; i < 200 && (peer.FetchPending() || peer.TableWidgetCount() == 0); i++)
            ctx->Yield(2);
        IM_CHECK(peer.TableWidgetCount() > 0);
        if (peer.TableWidgetCount() == 0) return;
        ctx->Yield(3);

        // Shown tables render inside the pane's "metric_tables_scroll" child, which
        // "//Main Window/**/" can't reach. A tall table scrolls in its own child
        // window under it, so take the outer list: gathering items from it reaches
        // into those children too.
        auto find_table_window = [&]() -> ImGuiWindow*
        {
            ImGuiWindow* found = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                if (found == nullptr && w->WasActive && strstr(w->Name, "metric_tables_scroll"))
                    found = w;
            return found;
        };
        ImGuiWindow* table_win = find_table_window();
        IM_CHECK(table_win != nullptr);
        if (table_win == nullptr) return;

        // Each metric row starts with an empty-label pin Checkbox("") in column 0,
        // followed by the metric-id cell (label like "0.1.3:Duration"). So the pin
        // control is the empty-label item just before a cell whose label starts with
        // a digit and contains a dot.
        SetRefWindow(ctx, table_win);
        ImGuiTestItemList items;
        ctx->GatherItems(&items, "");
        ImGuiID pin_checkbox = 0;
        for (int i = 1; i < items.GetSize(); i++)
        {
            const char* lbl = items[i]->DebugLabel;
            const bool looks_like_id =
                lbl[0] >= '0' && lbl[0] <= '9' && strchr(lbl, '.') != nullptr;
            if (looks_like_id && items[i - 1]->DebugLabel[0] == '\0')
            {
                pin_checkbox = items[i - 1]->ID;
                break;
            }
        }
        IM_CHECK(pin_checkbox != 0);
        if (pin_checkbox == 0) { ctx->SetRef("//Main Window"); return; }

        IM_CHECK(peer.PinnedCount() == 0);
        ctx->ItemClick(pin_checkbox);
        ctx->Yield(3);
        ctx->SetRef("//Main Window");

        // Remember what got pinned so we can check it survives the kernel switch.
        IM_CHECK(peer.PinnedCount() == 1);
        if (peer.PinnedCount() != 1) return;
        const MetricId pinned = peer.FirstPinned();

        // Switch kernels: the table refetches, but pins should persist
        // (ComputeTableView::RestoreMetricPining).
        uint32_t other_kernel = ComputeSelection::INVALID_SELECTION_ID;
        for (const KernelInfo* k : kernels)
            if (k != nullptr && k->id != baseline_kernel) { other_kernel = k->id; break; }
        IM_CHECK(other_kernel != ComputeSelection::INVALID_SELECTION_ID);

        // Wait for the refetch to START before draining: SelectKernel's event fires
        // a frame later, so an immediate drain would see no pending fetch and exit.
        sel->SelectKernel(other_kernel);
        for (int i = 0; i < 20 && !peer.FetchPending(); i++) ctx->Yield(1);
        for (int i = 0; i < 300 && (peer.FetchPending() || peer.TableWidgetCount() == 0); i++)
            ctx->Yield(2);

        const bool still_pinned = peer.IsPinned(pinned);

        // Restore before asserting: IM_CHECK aborts on failure, and pins + kernel
        // selection are shared across compute tests.
        sel->SelectKernel(baseline_kernel);
        ctx->Yield(3);
        for (int i = 0; i < 200 && peer.FetchPending(); i++) ctx->Yield(2);
        if (peer.IsPinned(pinned)) peer.Unpin(pinned);

        IM_CHECK(still_pinned);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_isa_source_scope_toggle");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        using Scope = IsaDataBuilder::SourceSamplingScope;
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // 2x2 grid: the ISA pane in the fourth box
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;

        ComputeIsaView* isa = ComputeKernelDetailsViewTestPeer{*kd}.IsaViewPtr();
        if (isa == nullptr)
        {
            ctx->LogWarning("SKIP: the database has no ISA lines");
            return;
        }
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const uint32_t workload    = sel->GetSelectedWorkload();
        const uint32_t auto_kernel = sel->GetSelectedKernel();
        const WorkloadInfo* workload_info =
            cv->GetDataProvider()->ComputeModel().GetWorkload(workload);
        IM_CHECK(workload_info != nullptr);
        if (workload_info == nullptr) return;
        const WorkloadSourceSamplingData& workload_sampling = workload_info->source_sampling_data;

        ctx->Yield(3);
        ComputeIsaViewTestPeer   peer{*isa};
        SourceCodeWidgetTestPeer source{peer.SourceWidget()};

        // Whether the source pane shows `scope` for the kernel's loaded data.
        // Each expectation is built apart from the widget's own rows.
        auto shows_scope = [&](const PcSamplingData& data, Scope scope) {
            std::vector<IsaDataBuilder::SourceRow> kernel_lines = IsaDataBuilder::BuildSourceLines(
                workload_sampling.source_files, source.SourceFileUuid());
            IsaDataBuilder::UpdateSourceSampling(
                kernel_lines, data, source.SourceFileUuid(),
                IsaDataBuilder::PrepareSampling(data), Scope::kKernel);
            std::unordered_map<uint64_t, uint64_t> stored_total_by_line;
            for (const PcSampleState& state : workload_sampling.source_line_sample_states)
                stored_total_by_line[state.source_line_uuid] = state.total_count;

            const std::vector<IsaDataBuilder::SourceRow>& lines = source.Lines();
            if (source.ShownScope() != scope || lines.size() != kernel_lines.size())
                return false;
            for (size_t i = 0; i < lines.size(); i++)
            {
                uint64_t expected = kernel_lines[i].sample_counts.total_count;
                if (scope == Scope::kWorkload)
                {
                    const auto stored_total = stored_total_by_line.find(lines[i].id);
                    expected = stored_total != stored_total_by_line.end()
                                   ? stored_total->second
                                   : 0;
                }
                if (lines[i].sample_counts.total_count != expected) return false;
            }
            return true;
        };
        // Stored samples of the shown file that sit on a row without a line
        // number: what the unattributed-samples strip reports for the workload.
        auto stored_unattributed = [&]() {
            std::unordered_map<uint64_t, uint64_t> stored_total_by_line;
            for (const PcSampleState& state : workload_sampling.source_line_sample_states)
                stored_total_by_line[state.source_line_uuid] = state.total_count;
            uint64_t total = 0;
            for (const SourceFile& file : workload_sampling.source_files)
            {
                if (file.source_file_uuid != source.SourceFileUuid()) continue;
                for (const SourceLine& line : file.source_lines)
                {
                    const auto stored_total =
                        stored_total_by_line.find(line.source_line_uuid);
                    if (line.line_number == 0 &&
                        stored_total != stored_total_by_line.end())
                        total += stored_total->second;
                }
            }
            return total;
        };
#ifdef ROCPROFVIS_DEVELOPER_MODE
        // The toggle is a developer-mode control.
        auto click_toggle = [&]() {
            ImGuiWindow* control_panel = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
            {
                if (w->WasActive && strstr(w->Name, "ControlPanel"))
                    control_panel = w;
            }
            IM_CHECK_RETV(control_panel != nullptr, false);
            SetRefWindow(ctx, control_panel);
            ctx->ItemClick("Aggregated mode/##switch");
            ctx->Yield(3);
            ctx->SetRef("//Main Window");
            return true;
        };
#endif

        int files_listed         = 0;
        int kernels_without_files = 0;
        int other_kernel_files   = 0;
        int other_file_samples   = 0;
        int kernels_with_source  = 0;
        int kernels_with_stored  = 0;
#ifdef ROCPROFVIS_DEVELOPER_MODE
        int lines_differing      = 0;
        bool toggle_clicked      = false;
#endif
        for (const KernelInfo* listed :
             cv->GetDataProvider()->ComputeModel().GetKernelInfoList(workload))
        {
            if (!listed->has_isa_lines) continue;
            const uint32_t kernel_id = listed->id;
            sel->SelectKernel(kernel_id);
            ctx->Yield(3);
            for (int i = 0; i < 1500 && !peer.LayersSettled(); i++)
                ctx->Yield(2);
            IM_CHECK(peer.SamplingLoaded());
            if (!peer.SamplingLoaded()) break;
            IM_CHECK(workload_sampling.state == PcSamplingLayerState::kRead);
            ctx->Yield(3);

            const KernelInfo* kernel =
                cv->GetDataProvider()->ComputeModel().GetKernelInfo(workload, kernel_id);
            IM_CHECK(kernel != nullptr);
            if (kernel == nullptr) break;
            const PcSamplingData& data = kernel->pc_sampling_data;
            // No instruction state may carry a source-line owner, and the reverse.
            for (const PcSampleState& state : data.pc_sample_states)
                IM_CHECK_EQ(state.source_line_uuid, 0u);
            for (const PcSampleState& state : workload_sampling.source_line_sample_states)
                IM_CHECK_EQ(state.instruction_uuid, 0u);
            if (peer.SourceLoaded() && !peer.HasKernelSourceFiles())
            {
                // No ISA-to-source mapping: the pane warns instead of opening a
                // file of another kernel, until the user picks one.
                kernels_without_files++;
                IM_CHECK(source.Lines().empty());
                IM_CHECK(source.MappingWarningShown());
                const uint64_t browsed_file = peer.FirstOtherKernelFile();
                if (browsed_file != 0)
                {
                    peer.SelectSourceFile(browsed_file);
                    ctx->Yield(3);
                    for (int i = 0; i < 1500 && !peer.LayersSettled(); i++)
                        ctx->Yield(2);
                    ctx->Yield(3);
                    IM_CHECK(peer.SourceLoaded());
                    IM_CHECK_EQ(source.SourceFileUuid(), browsed_file);
                    IM_CHECK(!source.MappingWarningShown());
                }
                continue;
            }
            if (!peer.SourceLoaded() || source.Lines().empty()) continue;
            kernels_with_source++;
            IM_CHECK(!source.MappingWarningShown());

            // The default follows the kernel: workload scope when the trace has
            // stored source-line states, the kernel aggregation otherwise.
#ifdef ROCPROFVIS_DEVELOPER_MODE
            IM_CHECK(peer.RequestedScope() == Scope::kWorkload);
#endif
            // The pane opens on one of the kernel's own files, never on a file
            // that only other kernels reach.
            IM_CHECK(peer.IsKernelSourceFile(source.SourceFileUuid()));
            files_listed = static_cast<int>(peer.SourceFileCount());
            const bool stored = !workload_sampling.source_line_sample_states.empty();
            IM_CHECK(shows_scope(data, stored ? Scope::kWorkload : Scope::kKernel));
            if (!stored) continue;
            kernels_with_stored++;

            IM_CHECK_EQ(source.UnattributedSamples(), stored_unattributed());

#ifdef ROCPROFVIS_DEVELOPER_MODE
            const uint64_t workload_unattributed = source.UnattributedSamples();
            if (!click_toggle()) break;
            toggle_clicked = true;
            ctx->LogInfo("kernel %u file %llu: samples without a line: workload %llu, "
                         "kernel %llu",
                         kernel_id,
                         static_cast<unsigned long long>(source.SourceFileUuid()),
                         static_cast<unsigned long long>(workload_unattributed),
                         static_cast<unsigned long long>(source.UnattributedSamples()));
            IM_CHECK(peer.RequestedScope() == Scope::kKernel);
            IM_CHECK(shows_scope(data, Scope::kKernel));
            const std::vector<IsaDataBuilder::SourceRow> kernel_scope_lines =
                source.Lines();

            // Back to the default, so later kernels and tests start from it.
            if (!click_toggle()) break;
            IM_CHECK(peer.RequestedScope() == Scope::kWorkload);
            IM_CHECK(shows_scope(data, Scope::kWorkload));
            for (size_t i = 0; i < kernel_scope_lines.size(); i++)
            {
                if (kernel_scope_lines[i].sample_counts.total_count !=
                    source.Lines()[i].sample_counts.total_count)
                    lines_differing++;
            }
#endif

            // A file of another kernel: no samples from this kernel, and the
            // stored whole-workload states of its lines are shown.
            const uint64_t other_file = peer.FirstOtherKernelFile();
            if (other_file == 0) continue;
            other_kernel_files++;
            peer.SelectSourceFile(other_file);
            ctx->Yield(3);
            for (int i = 0; i < 1500 && !peer.LayersSettled(); i++)
                ctx->Yield(2);
            IM_CHECK(peer.SourceLoaded());
            if (!peer.SourceLoaded()) break;
            ctx->Yield(3);
            IM_CHECK_EQ(source.SourceFileUuid(), other_file);
            IM_CHECK(shows_scope(data, Scope::kWorkload));
            IM_CHECK_EQ(source.UnattributedSamples(), stored_unattributed());
            for (const IsaDataBuilder::SourceRow& line : source.Lines())
            {
                if (line.sample_counts.total_count > 0) other_file_samples++;
            }
        }
        sel->SelectKernel(auto_kernel);
        ctx->Yield(3);

        ctx->LogInfo("kernels with source: %d, with stored source-line states: %d",
                     kernels_with_source, kernels_with_stored);
#ifdef ROCPROFVIS_DEVELOPER_MODE
        ctx->LogInfo("source lines differing between scopes: %d", lines_differing);
#endif
        ctx->LogInfo("files listed: %d, kernels listing files of other kernels: %d, "
                     "sampled lines seen in those files: %d, kernels warning about a "
                     "missing source mapping: %d",
                     files_listed, other_kernel_files, other_file_samples,
                     kernels_without_files);
        if (kernels_with_source == 0)
            ctx->LogWarning("SKIP: no kernel has source lines to show");
#ifdef ROCPROFVIS_DEVELOPER_MODE
        else if (!toggle_clicked)
            ctx->LogWarning("SKIP: no stored source-line states, toggle is disabled");
#endif
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_pan_hotkey");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        // Pan (A/D) shares the timeline's m_pseudo_focus gate, set by a mouse-down
        // in the graph; park on the first event to acquire it.
        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->MouseMoveToPos(event_center);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(2);

        // At zoom 1 the view spans the full range, so pan is clamped with no
        // headroom; zoom in first to make room to move.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_W);
        ctx->KeyPress(ImGuiKey_W);
        ctx->Yield(3);

        // Pan left first so the subsequent D pan always has right-headroom
        // regardless of where the zoom centered the view.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_A);
        ctx->KeyPress(ImGuiKey_A);
        ctx->Yield(3);

        const double v_min_before = tlv->GetViewCoords().v_min_x;

        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_D);
        ctx->Yield(3);
        const double v_min_right = tlv->GetViewCoords().v_min_x;
        IM_CHECK(v_min_right > v_min_before);

        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_A);
        ctx->Yield(3);
        const double v_min_left = tlv->GetViewCoords().v_min_x;
        IM_CHECK(v_min_left < v_min_right);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_vscroll");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->MouseMoveToPos(event_center);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(2);

        // Scroll step is a fraction of the max scroll offset, which is 0 when all
        // tracks fit the viewport; Up/Down then no-op and the assertion would
        // false-fail. Skip rather than assert on a trace with no headroom.
        if (TimelineViewTestPeer{*tlv}.MaxYScroll() <= 0.0f)
        {
            ctx->LogWarning("SKIP: all tracks fit the viewport, no vertical scroll headroom");
            return;
        }

        const double y_before = tlv->GetViewCoords().y;

        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_DownArrow);
        ctx->Yield(3);
        const double y_down = tlv->GetViewCoords().y;

        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_UpArrow);
        ctx->Yield(3);
        const double y_up = tlv->GetViewCoords().y;

        IM_CHECK(y_down > y_before);
        IM_CHECK(y_up < y_down);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_reset_view_button");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        // Dirty the view via zoom alone; vertical scroll can no-op when all
        // tracks fit the viewport, so it is not a reliable way off default.
        ctx->MouseMoveToPos(event_center);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(2);
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_W);
        ctx->KeyPress(ImGuiKey_W);
        ctx->Yield(3);

        const float zoom_dirty = tlv->GetViewCoords().z;
        IM_CHECK(zoom_dirty > 1.0f);

        // "Reset View" lives inside BeginChild("Toolbar") (no stable top-level
        // path), so reach it with a recursive wildcard search.
        ctx->SetRef("Main Window");
        ctx->ItemClick("**/Reset View");
        ctx->Yield(3);

        // Reset restores the full range (zoom ~1.0), not merely a smaller zoom;
        // pin to the default so a partial reset (e.g. still 2x) fails.
        const float  zoom_after = tlv->GetViewCoords().z;
        const double y_after    = tlv->GetViewCoords().y;
        IM_CHECK(zoom_after <= 1.0f + 0.01f);
        IM_CHECK(y_after == 0.0);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_compact_mode_toggle");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);
        FlameTrackItem* flame = TimelineViewTestPeer{*tlv}.FirstFlameTrack();
        IM_CHECK(flame != nullptr);
        if (flame == nullptr) return;

        // Click the real "Compact Mode" checkbox so the test covers the menu
        // wiring, not just the field. Turning it on shrinks the level height.
        const unsigned int fv_id = FlameTrackItemTestPeer{*flame}.FlameWindowId();
        const bool  orig_compact = flame->IsCompactMode();
        const float orig_height  = FlameTrackItemTestPeer{*flame}.LevelHeight();

        ImGuiWindow* menu = OpenTrackGearMenu(ctx, fv_id);
        if (menu == nullptr) return;  // logged skip inside the helper
        const bool clicked_on = ClickGearMenuItem(ctx, menu, "Compact Mode");
        ctx->PopupCloseAll();
        ctx->Yield(2);
        IM_CHECK(clicked_on);
        if (!clicked_on) return;

        const bool  on_compact = flame->IsCompactMode();
        const float on_height  = FlameTrackItemTestPeer{*flame}.LevelHeight();

        // Toggle back through the checkbox to restore state for later tests. A
        // peer restore backstops it in case the second click fails to register.
        ImGuiWindow* menu2       = OpenTrackGearMenu(ctx, fv_id);
        bool         clicked_off = false;
        if (menu2 != nullptr) clicked_off = ClickGearMenuItem(ctx, menu2, "Compact Mode");
        ctx->PopupCloseAll();
        ctx->Yield(2);
        if (flame->IsCompactMode() != orig_compact)
            FlameTrackItemTestPeer{*flame}.SetCompactMode(orig_compact);
        ctx->Yield(2);
        const bool  back_compact = flame->IsCompactMode();
        const float back_height  = FlameTrackItemTestPeer{*flame}.LevelHeight();

        IM_CHECK(on_compact != orig_compact);
        IM_CHECK(on_height != orig_height);
        IM_CHECK(clicked_off);
        IM_CHECK(back_compact == orig_compact);
        IM_CHECK(back_height == orig_height);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_mark_time_range");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Start from no event selection and no marked range.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        sel->ClearTimeRange();
        ctx->Yield(3);
        IM_CHECK(!sel->HasValidTimeRangeSelection());

        // The M (Toggle Mark) hotkey builds a time-range from the selected
        // events, so select one first. The hotkey shares the timeline's
        // pseudo-focus gate (set by a mouse-down in the graph), same as W/S/A/D.
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = FirstEventScreenCenter(
            ctx, TimelineViewTestPeer{*tlv}.FirstFlameWindowId(), event_center);
        IM_CHECK(have_center);
        if (!have_center) return;

        ctx->MouseMoveToPos(event_center);
        ctx->MouseClick(0);
        ctx->Yield(3);
        std::vector<uint64_t> ids;
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.size() >= 1);

        // M marks the selected events' time range.
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_M);
        ctx->Yield(3);
        IM_CHECK(sel->HasValidTimeRangeSelection());

        // M again clears the marked range (toggle).
        ctx->MouseMoveToPos(event_center);
        ctx->KeyPress(ImGuiKey_M);
        ctx->Yield(3);
        IM_CHECK(!sel->HasValidTimeRangeSelection());

        // Leave a clean selection state for following tests.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_event_color_mode");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);
        FlameTrackItem* flame = TimelineViewTestPeer{*tlv}.FirstFlameTrack();
        IM_CHECK(flame != nullptr);
        if (flame == nullptr) return;

        using ColorMode = EventTrackOptions::EventColorMode;
        auto label_for = [](ColorMode m) -> const char* {
            switch (m)
            {
                case ColorMode::kByEventName: return "Color by Name";
                case ColorMode::kByTimeLevel: return "Color by Time Level";
                case ColorMode::kNone:        return "No Color";
                default:                      return nullptr;  // kMixed has no radio
            }
        };

        // Click the real color-mode radio so the test covers the menu wiring,
        // not just the field. Switch to a different mode, then restore the
        // original by clicking its radio.
        const ColorMode orig  = FlameTrackItemTestPeer{*flame}.GetEventColorMode();
        const ColorMode other = (orig == ColorMode::kByTimeLevel)
                                    ? ColorMode::kByEventName
                                    : ColorMode::kByTimeLevel;
        const char* orig_label = label_for(orig);
        if (orig_label == nullptr)
        {
            ctx->LogWarning("SKIP: track color mode has no radio to restore to (kMixed)");
            return;
        }
        const unsigned int fv_id = FlameTrackItemTestPeer{*flame}.FlameWindowId();

        ImGuiWindow* menu = OpenTrackGearMenu(ctx, fv_id);
        if (menu == nullptr) return;  // logged skip inside the helper
        const bool clicked_other = ClickGearMenuItem(ctx, menu, label_for(other));
        ctx->PopupCloseAll();
        ctx->Yield(2);
        IM_CHECK(clicked_other);
        if (!clicked_other) return;
        const ColorMode changed = FlameTrackItemTestPeer{*flame}.GetEventColorMode();

        // Restore the original mode through its radio. A peer restore backstops
        // it in case the click fails to register.
        ImGuiWindow* menu2       = OpenTrackGearMenu(ctx, fv_id);
        bool         clicked_orig = false;
        if (menu2 != nullptr) clicked_orig = ClickGearMenuItem(ctx, menu2, orig_label);
        ctx->PopupCloseAll();
        ctx->Yield(2);
        if (FlameTrackItemTestPeer{*flame}.GetEventColorMode() != orig)
            FlameTrackItemTestPeer{*flame}.SetEventColorMode(orig);
        ctx->Yield(2);
        const ColorMode restored = FlameTrackItemTestPeer{*flame}.GetEventColorMode();

        IM_CHECK(changed == other);
        IM_CHECK(changed != orig);
        IM_CHECK(clicked_orig);
        IM_CHECK(restored == orig);
    };

    t = IM_REGISTER_TEST(e, "app", "common_settings_theme_toggle");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        SettingsManager& sm = SettingsManager::GetInstance();

        // Flip the theme the same way the Preferences combo does: mutate the live
        // user settings then ApplyUserSettings(old, save_json=false). The false
        // keeps it off the on-disk settings json. The applied palette (GetColor)
        // must follow, not just the bool, so assert a theme color changes too.
        // Restore at the end so later tests / a 2nd run see the original theme.
        const bool   orig_dark = sm.GetUserSettings().display_settings.use_dark_mode;
        const ImU32  orig_bg   = sm.GetColor(Colors::kBgMain);

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, and
        // SettingsManager is a process-global singleton, so asserting before the
        // restore would leak a flipped theme into every later test and the next run.
        UserSettings before = sm.GetUserSettings();
        sm.GetUserSettings().display_settings.use_dark_mode = !orig_dark;
        sm.ApplyUserSettings(before, false);
        ctx->Yield(2);
        const bool  flipped_dark = sm.GetUserSettings().display_settings.use_dark_mode;
        const ImU32 flipped_bg   = sm.GetColor(Colors::kBgMain);

        UserSettings flipped = sm.GetUserSettings();
        sm.GetUserSettings().display_settings.use_dark_mode = orig_dark;
        sm.ApplyUserSettings(flipped, false);
        ctx->Yield(2);
        const bool  back_dark = sm.GetUserSettings().display_settings.use_dark_mode;
        const ImU32 back_bg   = sm.GetColor(Colors::kBgMain);

        IM_CHECK(flipped_dark != orig_dark);
        IM_CHECK(flipped_bg != orig_bg);
        IM_CHECK(back_dark == orig_dark);
        IM_CHECK(back_bg == orig_bg);
    };

    t           = IM_REGISTER_TEST(e, "app", "common_settings_wheel_zoom");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        const SettingsManager& settings = SettingsManager::GetInstance();
        const bool             original = settings.WheelZoomsTimeline();
        IM_CHECK(!settings.GetDefaultUserSettings().display_settings.wheel_zooms);

        AppWindow::GetInstance()->ShowSettings(SettingsPanel::Display);
        ctx->Yield(3);
        ctx->SetRef("//Settings");
        ctx->ItemClick("**/Zoom with the scroll wheel");
        ctx->Yield(2);
        const bool toggled = settings.WheelZoomsTimeline();
        ctx->ItemClick("**/Cancel");
        ctx->SetRef("Main Window");
        ctx->Yield(2);
        IM_CHECK(toggled != original);
        IM_CHECK(settings.WheelZoomsTimeline() == original);
    };

    t = IM_REGISTER_TEST(e, "app", "common_settings_time_unit_change");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        SettingsManager& sm = SettingsManager::GetInstance();

        // Change the timeline time unit via the same path the Units combo uses,
        // then restore the original so later tests / a 2nd run see the default.
        const TimeFormat orig = sm.GetUserSettings().unit_settings.time_format;
        const TimeFormat other =
            (orig == TimeFormat::kNanoseconds) ? TimeFormat::kSeconds : TimeFormat::kNanoseconds;

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, and
        // SettingsManager is a process-global singleton, so asserting before the
        // restore would leak the changed time unit into later tests / the next run.
        UserSettings before = sm.GetUserSettings();
        sm.GetUserSettings().unit_settings.time_format = other;
        sm.ApplyUserSettings(before, false);
        ctx->Yield(2);
        const TimeFormat changed_fmt = sm.GetUserSettings().unit_settings.time_format;

        UserSettings changed = sm.GetUserSettings();
        sm.GetUserSettings().unit_settings.time_format = orig;
        sm.ApplyUserSettings(changed, false);
        ctx->Yield(2);
        const TimeFormat back_fmt = sm.GetUserSettings().unit_settings.time_format;

        IM_CHECK(changed_fmt == other);
        IM_CHECK(back_fmt == orig);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_histogram_normalization_toggle");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineModel& tl = tv->GetDataProvider()->DataModel().GetTimeline();

        // The All Tracks / Visible Tracks normalization toggle lives in the
        // histogram right-click popup (no stable path), so drive it through the
        // same model calls the menu items make. Assert the flag flips, then
        // restore the original so later tests / a 2nd run see the default.
        const bool orig_global = tl.IsNormalizeGlobal();

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, and the
        // TimelineModel is shared across every timeline test in the process, so
        // asserting before the restore would leak the flipped mode into later tests.
        tl.ToggleNormalization();
        tl.UpdateHistogram({});
        ctx->Yield(2);
        const bool toggled_global = tl.IsNormalizeGlobal();

        tl.ToggleNormalization();
        tl.UpdateHistogram({});
        ctx->Yield(2);
        const bool back_global = tl.IsNormalizeGlobal();

        IM_CHECK(toggled_global != orig_global);
        IM_CHECK(back_global == orig_global);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_kernel_select_changes");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        ctx->Yield(3);
        const uint32_t workload = sel->GetSelectedWorkload();
        IM_CHECK(workload != ComputeSelection::INVALID_SELECTION_ID);
        const uint32_t auto_kernel = sel->GetSelectedKernel();
        IM_CHECK(auto_kernel != ComputeSelection::INVALID_SELECTION_ID);

        std::vector<const KernelInfo*> kernels =
            cv->GetDataProvider()->ComputeModel().GetKernelInfoList(workload);
        if (kernels.size() < 2)
        {
            ctx->LogWarning("SKIP: workload has fewer than two kernels to switch between");
            return;
        }

        uint32_t other = ComputeSelection::INVALID_SELECTION_ID;
        for (const KernelInfo* k : kernels)
        {
            if (k != nullptr && k->id != auto_kernel) { other = k->id; break; }
        }
        IM_CHECK(other != ComputeSelection::INVALID_SELECTION_ID);

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, and
        // ComputeSelection is shared across compute tests, so asserting before the
        // restore would leak the non-auto kernel into later tests / the next run.
        sel->SelectKernel(other);
        ctx->Yield(3);
        const uint32_t selected = sel->GetSelectedKernel();

        sel->SelectKernel(auto_kernel);
        ctx->Yield(2);

        IM_CHECK(selected == other);
        IM_CHECK(selected != auto_kernel);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_event_search_finds_results");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        EventSearch* es = TraceViewTestPeer{*tv}.EventSearchPtr();
        IM_CHECK(es != nullptr);
        if (es == nullptr) return;

        // Clear so the searched flag starts from a known baseline (the harness
        // reuses one process interactively).
        es->Clear();
        ctx->Yield(2);
        IM_CHECK(es->Searched() == false);

        // The search term is coupled to the CI sample db (sample/rocpd-transpose.db):
        // it must name an event that exists AND is a searchable op type
        // (Launch/Dispatch/MemoryCopy/MemoryAllocate/LaunchSample -- see
        // EventSearch::Search). If the sample db changes, update it to a term the
        // new db contains.
        es->TextInput() = "hipLaunchKernel";
        es->Search();
        ctx->Yield(2);
        IM_CHECK(es->Searched() == true);

        // The fetch is deferred; let it drain (Update re-runs Search when the
        // request completes) before reading the result count.
        for (int i = 0; i < 60 && EventSearchTestPeer{*es}.RequestPending(); i++) ctx->Yield(2);
        ctx->Yield(5);
        IM_CHECK(EventSearchTestPeer{*es}.ResultCount() > 0);

        es->Clear();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_event_search_zero_result_and_clear");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        EventSearch* es = TraceViewTestPeer{*tv}.EventSearchPtr();
        IM_CHECK(es != nullptr);
        if (es == nullptr) return;

        // Clear so the searched flag starts from a known baseline (the harness
        // reuses one process interactively).
        es->Clear();
        ctx->Yield(2);
        IM_CHECK(es->Searched() == false);

        // A nonsense token no event name can contain, so the empty-result path is
        // exercised deterministically regardless of which db the harness was given.
        // Type into the real search field. RenderEventSearch runs the search on the
        // frame the focused field sees Enter, so Enter is what issues the query.
        ctx->SetRef("Main Window");
        ctx->ItemInput("**/search_bar/##input_text_with_clear");
        ctx->KeyCharsReplaceEnter("zzq_no_such_event_zzq");
        ctx->Yield(2);
        IM_CHECK(es->Searched() == true);

        // The fetch is deferred. Let it drain (Update re-runs Search when the
        // request completes) before reading the result count.
        for (int i = 0; i < 60 && EventSearchTestPeer{*es}.RequestPending(); i++) ctx->Yield(2);
        ctx->Yield(5);
        IM_CHECK(EventSearchTestPeer{*es}.ResultCount() == 0);

        // The X button is the clear path. IconButton pushes the glyph as an id and
        // draws it as the button, so the ref ends in the glyph twice.
        const std::string clear_ref =
            std::string("**/search_bar/") + ICON_X_CIRCLED + "/" + ICON_X_CIRCLED;
        ctx->ItemClick(clear_ref.c_str());
        ctx->Yield(2);
        IM_CHECK(es->Searched() == false);
        IM_CHECK(EventSearchTestPeer{*es}.ResultCount() == 0);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_summary_pie_kernel_select");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        SummaryView* sv = TraceViewTestPeer{*tv}.SummaryViewPtr();
        IM_CHECK(sv != nullptr);
        if (sv == nullptr) return;
        SummaryTopEvents* te =
            SummaryViewTestPeer{*sv}.TopEventsPtr(kRPVAnalysisSummaryCategoryKernel);
        IM_CHECK(te != nullptr);
        if (te == nullptr) return;

        // FetchSummary + SummaryTopEvents::Update only run while the Summary window is
        // shown; headless with no saved layout it may be closed, leaving the event
        // list null forever. Force it open ourselves rather than depending on another
        // test having flipped this shared setting earlier in the process.
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = true;

        // Summary data loads asynchronously; let Update() populate the event list.
        // EventCount() is 0 while m_op_events is still null.
        SummaryTopEventsTestPeer peer{*te};
        for (int i = 0; i < 60 && peer.EventCount() == 0; i++) ctx->Yield(2);

        // Pick a real kernel index, skipping the synthetic "Others" bucket (which
        // ToggleSelectEvent treats as a deselect). Bail if there's nothing else.
        size_t target = 0;
        if (peer.PaddedIdx() == target) target = 1;
        if (peer.EventCount() <= target)
        {
            ctx->LogWarning("SKIP: summary has no selectable top kernel for this trace");
            return;
        }

        // This drives the model (ToggleSelectEvent) and asserts selection state.
        // The pie is ImPlot-canvas drawn with no widget ID, so the click-to-index
        // hit-test is out of scope here; only the selection wiring is covered.

        // Clear to a known baseline (the harness reuses one process interactively).
        peer.ClearSelection();
        ctx->Yield(2);
        IM_CHECK(peer.SelectedIdx() == std::nullopt);

        peer.Select(target);
        ctx->Yield(2);
        IM_CHECK(peer.SelectedIdx().has_value());
        IM_CHECK(peer.SelectedIdx().value() == target);

        peer.ClearSelection();
        ctx->Yield(2);
        IM_CHECK(peer.SelectedIdx() == std::nullopt);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_summary_top_kernel_name");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        SummaryView* sv = TraceViewTestPeer{*tv}.SummaryViewPtr();
        IM_CHECK(sv != nullptr);
        if (sv == nullptr) return;
        SummaryTopEvents* te =
            SummaryViewTestPeer{*sv}.TopEventsPtr(kRPVAnalysisSummaryCategoryKernel);
        IM_CHECK(te != nullptr);
        if (te == nullptr) return;

        // The Summary fetch (FetchSummary) and SummaryTopEvents::Update both run only
        // when the Summary window is shown; headless with no saved layout it may be
        // closed, leaving the event list null forever. Force it open before draining the load.
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = true;

        // Summary data loads asynchronously; let Update() populate the event list.
        // EventCount() is 0 while m_op_events is still null.
        SummaryTopEventsTestPeer peer{*te};
        for (int i = 0; i < 60 && peer.EventCount() == 0; i++) ctx->Yield(2);

        IM_CHECK(peer.EventCount() > 0);
        IM_CHECK(!peer.EventName(0).empty());
        // The synthetic "Others" bucket totals everything past the top events, so it
        // can legitimately exceed the first entry; only rank the real events.
        for (size_t i = 1; i < peer.EventCount(); i++)
        {
            if (peer.PaddedIdx() == i) continue;
            IM_CHECK(peer.DurationSum(0) >= peer.DurationSum(i));
        }

    };

    t = IM_REGISTER_TEST(e, "app", "sys_summary_display_mode_switch");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        SummaryView* sv = TraceViewTestPeer{*tv}.SummaryViewPtr();
        IM_CHECK(sv != nullptr);
        if (sv == nullptr) return;
        SummaryTopEvents* te =
            SummaryViewTestPeer{*sv}.TopEventsPtr(kRPVAnalysisSummaryCategoryKernel);
        IM_CHECK(te != nullptr);
        if (te == nullptr) return;

        // The Pie/Bar/Table switcher renders only once the Summary window is
        // shown and its event list has loaded; force it open and drain the
        // async fetch first (mirrors sys_summary_top_kernel_name).
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = true;
        SummaryTopEventsTestPeer peer{*te};
        for (int i = 0; i < 60 && peer.EventCount() == 0; i++) ctx->Yield(2);
        IM_CHECK(peer.EventCount() > 0);

        // The switcher lives in the "Kernel Executions" tab and only the active tab
        // renders, so bring it to the front before clicking.
        TabContainer* tc = SummaryViewTestPeer{*sv}.TabContainerPtr();
        IM_CHECK(tc != nullptr);
        if (tc == nullptr) return;
        tc->SetActiveTab("Kernel Executions");

        // Reaching this point means the load path ran (not the skip), so the
        // mode assertions below genuinely exercise the switcher. Default is Pie.
        ctx->Yield(2);
        IM_CHECK(peer.IsDisplayPie());

        // The switcher is three IconButtons in the "Summary" window. IconButton
        // does PushID(glyph)+Button(glyph), so each button's ref ends in the icon
        // glyph twice (rocprovfis_icon_defines.h). The "**/" hops the dynamic
        // layout ids between the window and the button (clamped_view/RightColumn/
        // TopRow hashes that vary per build). Poll the mode after each click rather
        // than a fixed yield: the click settles over a variable number of frames.
        std::string bar_ref = std::string("//Summary/**/") + ICON_CHART_BAR + "/" + ICON_CHART_BAR;
        ctx->ItemClick(bar_ref.c_str());
        for (int i = 0; i < 30 && !peer.IsDisplayBar(); i++) ctx->Yield(2);
        IM_CHECK(peer.IsDisplayBar());

        std::string table_ref = std::string("//Summary/**/") + ICON_LIST + "/" + ICON_LIST;
        ctx->ItemClick(table_ref.c_str());
        for (int i = 0; i < 30 && !peer.IsDisplayTable(); i++) ctx->Yield(2);
        IM_CHECK(peer.IsDisplayTable());

        std::string pie_ref = std::string("//Summary/**/") + ICON_CHART_PIE + "/" + ICON_CHART_PIE;
        ctx->ItemClick(pie_ref.c_str());
        for (int i = 0; i < 30 && !peer.IsDisplayPie(); i++) ctx->Yield(2);
        IM_CHECK(peer.IsDisplayPie());
    };

    t = IM_REGISTER_TEST(e, "app", "compute_kernel_table_matches_metrics_by_name");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        KernelMetricTable* kmt = ComputeKernelDetailsViewTestPeer{*kd}.KernelMetricTablePtr();
        IM_CHECK(kmt != nullptr);
        if (kmt == nullptr) return;

        // Another architecture's workload: "VALU FLOPs" has id 7 there, and id 3
        // is a different metric.
        WorkloadInfo workload;
        AvailableMetrics& metrics = workload.available_metrics;
        metrics.list = { { 0, 2, 1, 7, "VALU FLOPs", "", "" },
                         { 1, 2, 1, 3, "LDS Bandwidth", "", "" } };
        AvailableMetrics::Table table;
        table.id          = 1;
        table.value_names = { "Avg" };
        for (AvailableMetrics::Entry& entry : metrics.list)
        {
            table.entries.emplace(entry.id, entry);
            table.ordered_entries.push_back(&entry);
        }
        AvailableMetrics::Category category;
        category.id = 2;
        category.tables.emplace(table.id, std::move(table));
        metrics.tree.emplace(category.id, std::move(category));

        // Picked elsewhere: VALU FLOPs as id 3, a metric this workload lacks, and
        // LDS Bandwidth, whose id matches.
        const std::vector<std::pair<AvailableMetrics::Entry, std::string>> picks = {
            { { 0, 2, 1, 3, "VALU FLOPs", "", "" }, "Avg" },
            { { 0, 2, 1, 9, "Missing Metric", "", "" }, "Avg" },
            { { 0, 2, 1, 3, "LDS Bandwidth", "", "" }, "Avg" },
        };
        KernelMetricTableTestPeer peer{*kmt};
        std::vector<std::string> query;
        std::vector<bool>        present;
        IM_CHECK(peer.WorkloadQuery(workload, picks, -1, query, present));
        IM_CHECK(query == std::vector<std::string>({ "2.1.7:Avg", "2.1.3:Avg" }));
        IM_CHECK(present == std::vector<bool>({ true, false, true }));

        // A filter on the metric it lacks: none of its kernels can match.
        query.clear();
        IM_CHECK(!peer.WorkloadQuery(workload, picks, 1, query, present));

        // Added on another workload, then matched to this one's: the stored query
        // still has the other's id, which here is a different metric.
        const std::vector<std::pair<AvailableMetrics::Entry, std::string>> remapped = {
            { { 0, 2, 1, 7, "VALU FLOPs", "", "" }, "Avg" },
        };
        const std::vector<std::string> stored = { "2.1.3:Avg" };
        query.clear();
        IM_CHECK(peer.WorkloadQuery(workload, remapped, -1, query, present, &stored));
        IM_CHECK(query == std::vector<std::string>({ "2.1.7:Avg" }));

        // The same metric sent from a workload where it has another id is a
        // duplicate; another value of it is not.
        IM_CHECK(peer.HasMetric(remapped, { 0, 2, 1, 3, "VALU FLOPs", "", "" }, "Avg"));
        IM_CHECK(!peer.HasMetric(remapped, { 0, 2, 1, 3, "VALU FLOPs", "", "" }, "Max"));
        IM_CHECK(!peer.HasMetric(remapped, { 0, 2, 1, 7, "LDS Bandwidth", "", "" }, "Avg"));
    };

    t = IM_REGISTER_TEST(e, "app", "compute_kernel_table_loads_sorted");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ctx->Yield(3);
        KernelMetricTable* kt = ComputeKernelDetailsViewTestPeer{*kd}.KernelMetricTablePtr();
        IM_CHECK(kt != nullptr);
        if (kt == nullptr) return;

        // The table fetches its rows in response to a workload-selection event.
        // The initial auto-select (ComputeView::CreateView) fires before this view
        // subscribes, so the table starts empty; drive the fetch ourselves for the
        // already-selected workload.
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const uint32_t workload = sel->GetSelectedWorkload();
        IM_CHECK(workload != ComputeSelection::INVALID_SELECTION_ID);
        kt->FetchData(workload);

        // Wait for the rows to arrive: the table registers its own ImGui window
        // (name contains "kernel_selection_table") only once BeginTable runs, which
        // requires non-empty data. Its presence proves the table rendered populated.
        ImGuiWindow* table_win = nullptr;
        for (int i = 0; i < 120 && table_win == nullptr; i++)
        {
            ctx->Yield(2);
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                if (strstr(w->Name, "kernel_selection_table")) { table_win = w; break; }
        }
        IM_CHECK(table_win != nullptr);

        // On load the table sorts by the Duration column (index 2), descending
        // (KernelMetricTable ctor: DURATION_COLUMN_INDEX + kRPVControllerSortOrderDescending).
        KernelMetricTableTestPeer peer{*kt};
        for (int i = 0; i < 300 && peer.Fetching(); i++) ctx->Yield(2);
        IM_CHECK(peer.SortColumnIndex() == 2);

        // Every workload's kernels are listed, once each.
        size_t kernel_count = 0;
        for (const WorkloadInfo* w : cv->GetDataProvider()->ComputeModel().GetWorkloadList())
            kernel_count += w ? w->kernels.size() : 0;
        IM_CHECK(peer.Rows().size() == kernel_count);
        IM_CHECK(peer.RowWorkloads().size() == peer.Rows().size());

        // Prove the rows actually loaded in that order rather than just trusting the
        // ctor default (which would pass even on an empty/unsorted fetch): the
        // Duration cells are plain ns integers, so assert the column is monotonically
        // non-increasing across the merged workloads. Header col 2 is "Duration (ns)".
        const std::vector<std::vector<std::string>>& rows = peer.Rows();
        if (rows.size() < 2)
        {
            ctx->LogWarning("SKIP: fewer than two kernel rows to verify sort order");
            return;
        }
        for (size_t r = 1; r < rows.size(); r++)
        {
            IM_CHECK(rows[r - 1].size() > 2 && rows[r].size() > 2);
            if (rows[r - 1].size() <= 2 || rows[r].size() <= 2) return;
            const double prev = std::strtod(rows[r - 1][2].c_str(), nullptr);
            const double cur  = std::strtod(rows[r][2].c_str(), nullptr);
            IM_CHECK(prev >= cur);
        }
    };

    t = IM_REGISTER_TEST(e, "app", "compute_kernel_table_keeps_sort_when_querying");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // kernel rail in Table mode
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        KernelMetricTable* kt = ComputeKernelDetailsViewTestPeer{*kd}.KernelMetricTablePtr();
        IM_CHECK(kt != nullptr);
        if (kt == nullptr) return;
        KernelMetricTableTestPeer peer{*kt};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const WorkloadInfo* workload =
            cv->GetDataProvider()->ComputeModel().GetWorkload(sel->GetSelectedWorkload());
        if (workload == nullptr || workload->available_metrics.ordered_categories.empty() ||
            workload->available_metrics.ordered_categories[0]->ordered_tables.empty() ||
            workload->available_metrics.ordered_categories[0]->ordered_tables[0]
                ->ordered_entries.empty())
        {
            ctx->LogWarning("SKIP: the workload has no metrics to add as a column");
            return;
        }

        kt->FetchData(sel->GetSelectedWorkload());
        for (int i = 0; i < 300 && (peer.Fetching() || peer.Rows().empty()); i++) ctx->Yield(2);
        IM_CHECK(!peer.Rows().empty());
        if (peer.Rows().empty()) return;
        ctx->Yield(3);

        auto find_table = []() -> ImGuiTable* {
            ImGuiContext& g = *ImGui::GetCurrentContext();
            for (int i = 0; i < g.Tables.GetMapSize(); i++)
            {
                ImGuiTable* table = g.Tables.TryGetMapData(i);
                if (table && table->InnerWindow && table->LastFrameActive >= g.FrameCount - 2 &&
                    strstr(table->InnerWindow->Name, "kernel_selection_table"))
                    return table;
            }
            return nullptr;
        };
        auto wait_fetch = [&]() {
            for (int i = 0; i < 300 && peer.Fetching(); i++) ctx->Yield(2);
            ctx->Yield(3);
        };
        auto names_sorted = [&](int order) {
            const std::vector<std::vector<std::string>>& rows = peer.Rows();
            for (size_t r = 1; r < rows.size(); r++)
            {
                const bool ok = order == kRPVControllerSortOrderAscending
                                    ? rows[r - 1][1] <= rows[r][1]
                                    : rows[r - 1][1] >= rows[r][1];
                if (!ok) return false;
            }
            return true;
        };

        // Re-sort by name from its header.
        ImGuiTable* table = find_table();
        IM_CHECK(table != nullptr);
        if (table == nullptr) return;
        ctx->TableClickHeader(table->ID, "Name");
        wait_fetch();
        IM_CHECK(peer.SortColumnIndex() == 1);
        const int name_order = peer.SortOrder();
        IM_CHECK(names_sorted(name_order));

        // A query adding a metric column keeps that sort.
        const AvailableMetrics::Table* metric_table =
            workload->available_metrics.ordered_categories[0]->ordered_tables[0];
        const AvailableMetrics::Entry* entry = metric_table->ordered_entries[0];
        const size_t columns_before = peer.MetricColumnCount();
        kt->SetExternalQuery(MetricId{ entry->category_id, entry->table_id, entry->id },
                             metric_table->value_names.empty() ? std::string()
                                                                : metric_table->value_names[0]);
        wait_fetch();
        const size_t columns_after   = peer.MetricColumnCount();
        const int    sort_after      = peer.SortColumnIndex();
        const int    order_after     = peer.SortOrder();
        const bool   sorted_after    = names_sorted(name_order);
        CaptureForReview(ctx, "kernel_table_sorted_with_metric");

        // Restore: sort by duration again and drop the added column.
        table = find_table();
        if (table != nullptr)
        {
            for (int i = 0; i < 2 && !(peer.SortColumnIndex() == 2 &&
                                       peer.SortOrder() == kRPVControllerSortOrderDescending);
                 i++)
            {
                ctx->TableClickHeader(table->ID, "Duration (ns)");
                wait_fetch();
            }
        }
        kt->ClearData();
        wait_fetch();

        IM_CHECK(columns_after == columns_before + 1);
        IM_CHECK(sort_after == 1);
        IM_CHECK(order_after == name_order);
        IM_CHECK(sorted_after);
    };

    // Removing metric columns keeps the sort on its column, or on Duration once that
    // column is gone, rather than ImGui's fallback to the first column.
    t = IM_REGISTER_TEST(e, "app", "compute_kernel_table_sort_after_column_removed");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // kernel rail in Table mode
        if (panels_guard.kd == nullptr) return;
        KernelMetricTable* kt =
            ComputeKernelDetailsViewTestPeer{*panels_guard.kd}.KernelMetricTablePtr();
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(kt != nullptr);
        IM_CHECK(sel != nullptr);
        if (kt == nullptr || sel == nullptr) return;
        KernelMetricTableTestPeer peer{*kt};
        const WorkloadInfo* workload =
            cv->GetDataProvider()->ComputeModel().GetWorkload(sel->GetSelectedWorkload());
        std::vector<std::pair<MetricId, std::string>> picks;
        if (workload)
        {
            for (const AvailableMetrics::Entry& entry : workload->available_metrics.list)
            {
                const AvailableMetrics::Table& table =
                    workload->available_metrics.tree.at(entry.category_id)
                        .tables.at(entry.table_id);
                if (picks.size() < 2 && !table.value_names.empty())
                    picks.emplace_back(MetricId{ entry.category_id, entry.table_id, entry.id },
                                       table.value_names[0]);
            }
        }
        if (picks.size() < 2)
        {
            ctx->LogWarning("SKIP: needs two metrics");
            return;
        }
        auto settle = [&]() {
            ctx->Yield(3);
            for (int i = 0; i < 300 && peer.Fetching(); i++) ctx->Yield(2);
            ctx->Yield(6);
            for (int i = 0; i < 300 && peer.Fetching(); i++) ctx->Yield(2);
        };
        constexpr int DURATION     = 2;
        constexpr int FIRST_METRIC = 4;
        auto sorts_by = [&](int column) {
            return peer.SortColumnIndex() == column &&
                   peer.SortOrder() == kRPVControllerSortOrderDescending;
        };
        kt->ClearData();
        kt->SetSort(DURATION, false);
        settle();
        for (const std::pair<MetricId, std::string>& pick : picks)
        {
            kt->SetExternalQuery(pick.first, pick.second);
            settle();
        }
        const size_t added = peer.MetricColumnCount();
        kt->SetSort(FIRST_METRIC + 1, false);
        settle();
        peer.RemoveMetricColumn(0);  // The sorted column moves left.
        settle();
        const bool followed = sorts_by(FIRST_METRIC);
        kt->SetSort(FIRST_METRIC, false);
        settle();
        peer.RemoveMetricColumn(0);  // The sorted column itself.
        settle();
        const bool removed = sorts_by(DURATION);

        kt->SetExternalQuery(picks[0].first, picks[0].second);
        settle();
        kt->SetSort(FIRST_METRIC, false);
        settle();
        peer.ResetPreset();
        settle();
        const bool reset = sorts_by(DURATION);
        kt->SetSort(DURATION, false);
        settle();

        IM_CHECK_EQ(added, (size_t)2);
        IM_CHECK(followed);
        IM_CHECK(removed);
        IM_CHECK(reset);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_kernel_list_follows_table");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // kernel rail in Table mode
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        KernelMetricTable* kt = kd_peer.KernelMetricTablePtr();
        IM_CHECK(kt != nullptr);
        if (kt == nullptr) return;
        KernelMetricTableTestPeer peer{*kt};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        const std::vector<const WorkloadInfo*>& workloads =
            cv->GetDataProvider()->ComputeModel().GetWorkloadList();
        size_t kernel_count = 0;
        for (const WorkloadInfo* w : workloads)
            kernel_count += w ? w->kernels.size() : 0;

        kt->FetchData(sel->GetSelectedWorkload());
        for (int i = 0; i < 300 && (peer.Fetching() || peer.Rows().empty()); i++) ctx->Yield(2);
        IM_CHECK(!peer.Rows().empty());
        if (peer.Rows().empty()) return;
        ctx->Yield(3);

        auto find_table = []() -> ImGuiTable* {
            ImGuiContext& g = *ImGui::GetCurrentContext();
            for (int i = 0; i < g.Tables.GetMapSize(); i++)
            {
                ImGuiTable* table = g.Tables.TryGetMapData(i);
                if (table && table->InnerWindow && table->LastFrameActive >= g.FrameCount - 2 &&
                    strstr(table->InnerWindow->Name, "kernel_selection_table"))
                    return table;
            }
            return nullptr;
        };
        auto wait_fetch = [&]() {
            for (int i = 0; i < 300 && peer.Fetching(); i++) ctx->Yield(2);
            ctx->Yield(3);
        };
        // The List shows the table's rows in its order, workload by workload.
        auto table_order = [&]() {
            std::vector<std::pair<uint32_t, uint32_t>> order;
            const std::vector<std::vector<std::string>>& rows = peer.Rows();
            for (const WorkloadInfo* w : workloads)
            {
                for (size_t r = 0; w && r < rows.size(); r++)
                {
                    if (peer.RowWorkloads()[r] == w->id)
                        order.emplace_back(w->id, static_cast<uint32_t>(
                                                      std::strtoul(rows[r][0].c_str(), nullptr, 10)));
                }
            }
            return order;
        };
        auto list_follows = [&]() { return kd_peer.ListedKernels() == table_order(); };
        const bool lists_every_kernel = kd_peer.ListedKernels().size() == kernel_count;
        const bool follows_default    = list_follows();

        // Re-sort the table by name.
        ImGuiTable* table = find_table();
        IM_CHECK(table != nullptr);
        if (table == nullptr) return;
        ctx->TableClickHeader(table->ID, "Name");
        wait_fetch();
        const bool sorted_by_name = peer.SortColumnIndex() == 1;
        const bool follows_sort   = list_follows();

        // The List's sort menu sorts the table (Invocations, ascending).
        kt->SetSort(3, true);
        wait_fetch();
        const bool list_sorts_table = peer.SortColumnIndex() == 3 &&
                                      peer.SortOrder() == kRPVControllerSortOrderAscending;
        const bool follows_list_sort = list_follows();

        // Filter out the shortest kernels (Duration > the least duration).
        const std::vector<std::vector<std::string>>& rows = peer.Rows();
        size_t shortest = 0;
        bool   distinct = false;
        for (size_t r = 1; r < rows.size(); r++)
        {
            const double cur = std::strtod(rows[r][2].c_str(), nullptr);
            const double min = std::strtod(rows[shortest][2].c_str(), nullptr);
            distinct = distinct || cur != min;
            if (cur < min) shortest = r;
        }
        size_t filtered_rows   = 0;
        bool   follows_filter  = false;
        if (distinct)
        {
            const std::string filter = "> " + rows[shortest][2];
            peer.ApplyFilter(2, filter.c_str());
            wait_fetch();
            filtered_rows  = peer.Rows().size();
            follows_filter = list_follows() && kd_peer.ListedKernels().size() == filtered_rows;
            kd_peer.SetKernelRailTable(false);
            ctx->Yield(5);
            CaptureForReview(ctx, "kernel_list_follows_table_filter");
            kd_peer.SetKernelRailTable(true);
            ctx->Yield(3);
            kt->ClearAllFilters();
            wait_fetch();
        }
        else
        {
            ctx->LogWarning("SKIP filter check: every kernel has the same duration");
        }

        // The name filter is plain text shared by the table and the List.
        const std::string name = peer.Rows().front()[1];
        kt->SetNameFilter(name);
        kd_peer.SetKernelRailTable(false);
        ctx->Yield(5);
        const std::vector<std::pair<uint32_t, uint32_t>> shown = kd_peer.ShownKernels();
        bool shown_match = !shown.empty();
        for (const std::pair<uint32_t, uint32_t>& item : shown)
        {
            const KernelInfo* kernel =
                cv->GetDataProvider()->ComputeModel().GetKernelInfo(item.first, item.second);
            shown_match = shown_match && kernel && kernel->name.find(name) != std::string::npos;
        }
        kt->SetNameFilter("");
        kd_peer.SetKernelRailTable(true);
        ctx->Yield(3);

        // A filter the query cannot apply succeeds with no rows and is reported.
        peer.ApplyFilter(2, "5");
        wait_fetch();
        const bool invalid_filter_reported = peer.ShowedFetchError();

        // Restore: no filters, sorted by duration again.
        kt->ClearAllFilters();
        kt->SetSort(2, false);
        wait_fetch();

        IM_CHECK(lists_every_kernel);
        IM_CHECK(follows_default);
        IM_CHECK(sorted_by_name);
        IM_CHECK(follows_sort);
        IM_CHECK(list_sorts_table);
        IM_CHECK(follows_list_sort);
        IM_CHECK(shown_match);
        IM_CHECK(invalid_filter_reported);
        if (distinct)
        {
            IM_CHECK(filtered_rows > 0 && filtered_rows < kernel_count);
            IM_CHECK(follows_filter);
        }
        IM_CHECK(peer.Rows().size() == kernel_count);
        IM_CHECK(list_follows());
    };

    t = IM_REGISTER_TEST(e, "app", "compute_isa_compare_shows_a_or_b");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputePanelsGuard panels_guard{ cv };  // 2x2 grid: the ISA pane in the fourth box
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputeIsaView* isa = kd_peer.IsaViewPtr();
        if (isa == nullptr)
        {
            ctx->LogWarning("SKIP: the database has no ISA lines");
            return;
        }
        ComputeIsaViewTestPeer isa_peer{*isa};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        ctx->Yield(3);

        const ComputeDataModel& model = cv->GetDataProvider()->ComputeModel();
        const uint32_t a_workload = sel->GetSelectedWorkload();
        const uint32_t a_kernel   = sel->GetSelectedKernel();
        const KernelInfo* a_info  = model.GetKernelInfo(a_workload, a_kernel);
        uint32_t b_workload = ComputeSelection::INVALID_SELECTION_ID;
        uint32_t b_kernel   = ComputeSelection::INVALID_SELECTION_ID;
        for (const WorkloadInfo* w : model.GetWorkloadList())
        {
            for (const KernelInfo* k : w ? model.GetKernelInfoList(w->id)
                                         : std::vector<const KernelInfo*>())
            {
                if (k && k->has_isa_lines && !(w->id == a_workload && k->id == a_kernel) &&
                    b_kernel == ComputeSelection::INVALID_SELECTION_ID)
                {
                    b_workload = w->id;
                    b_kernel   = k->id;
                }
            }
        }
        if (a_info == nullptr || !a_info->has_isa_lines ||
            b_kernel == ComputeSelection::INVALID_SELECTION_ID)
        {
            ctx->LogWarning("SKIP: needs two kernels with ISA lines");
            return;
        }
        auto wait_isa = [&](uint32_t kernel) {
            for (int i = 0; i < 300 && !(isa_peer.CurrentKernelId() == kernel &&
                                         isa_peer.IsaLoaded());
                 i++)
                ctx->Yield(2);
            ctx->Yield(3);
        };
        wait_isa(a_kernel);

        // Comparing opens the ISA pane on A.
        kd_peer.CompareWith(b_workload, b_kernel);
        ctx->Yield(3);
        const bool comparing  = kd_peer.IsComparing();
        const bool opens_on_a = !kd_peer.IsaShowsB() && isa_peer.FollowsSelection() &&
                                isa_peer.CurrentKernelId() == a_kernel;

        // B shows the compare target's ISA; the selection stays A.
        kd_peer.ShowIsaSide(CompareSide::kB);
        wait_isa(b_kernel);
        const bool shows_b = isa_peer.CurrentWorkloadId() == b_workload &&
                             isa_peer.CurrentKernelId() == b_kernel && isa_peer.IsaLoaded() &&
                             !isa_peer.FollowsSelection() &&
                             sel->GetSelectedKernel() == a_kernel;
        CaptureForReview(ctx, "isa_compare_b");

        // A goes back to the selection.
        kd_peer.ShowIsaSide(CompareSide::kA);
        wait_isa(a_kernel);
        const bool shows_a = isa_peer.CurrentKernelId() == a_kernel && isa_peer.IsaLoaded() &&
                             isa_peer.FollowsSelection();
        CaptureForReview(ctx, "isa_compare_a");

        // Stopping while on B returns to the selection.
        kd_peer.ShowIsaSide(CompareSide::kB);
        wait_isa(b_kernel);
        kd_peer.StopCompare();
        wait_isa(a_kernel);
        const bool stop_follows = isa_peer.FollowsSelection() &&
                                  isa_peer.CurrentKernelId() == a_kernel;

        IM_CHECK(comparing);
        IM_CHECK(opens_on_a);
        IM_CHECK(shows_b);
        IM_CHECK(shows_a);
        IM_CHECK(stop_follows);
    };

    t = IM_REGISTER_TEST(e, "app", "compute_workload_details_compare_shows_a_or_b");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        ComputeView* cv = GetComputeViewOrSkip(ctx);
        if (!cv) return;
        ComputeKernelDetailsView* kd = ComputeViewTestPeer{*cv}.KernelDetailsPtr();
        IM_CHECK(kd != nullptr);
        if (kd == nullptr) return;
        ComputeKernelDetailsViewTestPeer kd_peer{*kd};
        ComputeWorkloadView* wv = kd_peer.WorkloadViewPtr();
        IM_CHECK(wv != nullptr);
        if (wv == nullptr) return;
        ComputeWorkloadViewTestPeer wv_peer{*wv};
        ComputeSelection* sel = ComputeViewTestPeer{*cv}.ComputeSelectionPtr();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // B: a kernel of another workload when there is one, else of A's.
        const ComputeDataModel& model      = cv->GetDataProvider()->ComputeModel();
        const uint32_t          a_workload = sel->GetSelectedWorkload();
        const uint32_t          a_kernel   = sel->GetSelectedKernel();
        uint32_t b_workload = ComputeSelection::INVALID_SELECTION_ID;
        uint32_t b_kernel   = ComputeSelection::INVALID_SELECTION_ID;
        for (const WorkloadInfo* w : model.GetWorkloadList())
        {
            for (const KernelInfo* k : w ? model.GetKernelInfoList(w->id)
                                         : std::vector<const KernelInfo*>())
            {
                const bool other_workload = w->id != a_workload;
                if (k && !(w->id == a_workload && k->id == a_kernel) &&
                    (b_kernel == ComputeSelection::INVALID_SELECTION_ID ||
                     (other_workload && b_workload == a_workload)))
                {
                    b_workload = w->id;
                    b_kernel   = k->id;
                }
            }
        }
        if (b_kernel == ComputeSelection::INVALID_SELECTION_ID)
        {
            ctx->LogWarning("SKIP: the database has only one kernel");
            return;
        }

        CompareGuard       compare_guard{ kd_peer };
        ComputePanelsGuard panels_guard{ cv };
        panels_guard.Layout().slots[3] =
            static_cast<int32_t>(ComputePane::kWorkloadDetails);
        ctx->Yield(3);
        auto shown_workload = [&]() {
            return wv_peer.WorkloadInfoPtr() ? wv_peer.WorkloadInfoPtr()->id
                                             : ComputeSelection::INVALID_SELECTION_ID;
        };

        // Comparing opens the panel on A.
        kd_peer.CompareWith(b_workload, b_kernel);
        ctx->Yield(3);
        const bool comparing  = kd_peer.IsComparing();
        const bool opens_on_a = !kd_peer.WorkloadShowsB() && wv_peer.FollowsSelection() &&
                                shown_workload() == a_workload;

        // B shows the compare target's workload; the selection stays A.
        kd_peer.ShowWorkloadSide(CompareSide::kB);
        ctx->Yield(3);
        const bool shows_b = shown_workload() == b_workload && !wv_peer.FollowsSelection() &&
                             sel->GetSelectedKernel() == a_kernel;
        CaptureForReview(ctx, "workload_compare_b");

        // A goes back to the selection.
        kd_peer.ShowWorkloadSide(CompareSide::kA);
        ctx->Yield(3);
        const bool shows_a = shown_workload() == a_workload && wv_peer.FollowsSelection();

        // Stopping while on B returns to the selection.
        kd_peer.ShowWorkloadSide(CompareSide::kB);
        ctx->Yield(3);
        kd_peer.StopCompare();
        ctx->Yield(3);
        const bool stop_follows = wv_peer.FollowsSelection() && shown_workload() == a_workload;

        IM_CHECK(comparing);
        IM_CHECK(opens_on_a);
        IM_CHECK(shows_b);
        IM_CHECK(shows_a);
        IM_CHECK(stop_follows);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_select_named_track_event");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Event chart items populate after the track's data fetch drains, so poll
        // for a flame track that has at least one event before reaching in.
        FlameTrackItem* flame    = nullptr;
        uint64_t        track_id = 0;
        for (int i = 0; i < 60 && flame == nullptr; i++)
        {
            for (FlameTrackItem* candidate :
                 TimelineViewTestPeer{*tlv}.DisplayedFlameTracks())
            {
                if (FlameTrackItemTestPeer{*candidate}.ChartItemCount() > 0)
                {
                    flame    = candidate;
                    track_id = candidate->GetID();
                    break;
                }
            }
            if (flame == nullptr) ctx->Yield(2);
        }
        if (flame == nullptr)
        {
            ctx->LogWarning("SKIP: no flame track has events to select by identity");
            return;
        }

        // Target the earliest event by timestamp (chart-item order is not stable,
        // so identity comes from the (name, start_ts) pair, not an index).
        uint64_t    uuid     = 0;
        std::string name;
        double      start_ts = 0.0;
        bool        have_event =
            FlameTrackItemTestPeer{*flame}.EarliestEvent(uuid, name, start_ts);
        IM_CHECK(have_event);
        if (!have_event) return;

        // Selection is dispatched through EventManager, so clear then yield before
        // asserting the empty baseline.
        sel->UnselectAllEvents();
        ctx->Yield(3);
        std::vector<uint64_t> ids;
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.empty());

        // Select that exact event by its (track, uuid) identity, the same call the
        // flame track makes on a bar click.
        sel->SelectTrackEvent(track_id, uuid);
        ctx->Yield(3);
        IM_CHECK(sel->EventSelected(uuid));
        ids.clear();
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.size() == 1 && ids[0] == uuid);

        // Leave a clean selection for following tests.
        sel->UnselectAllEvents();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_track_selection_modifiers");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        std::vector<FlameTrackItem*> tracks;
        for (int i = 0; i < 60 && tracks.size() < 3; i++)
        {
            tracks = TimelineViewTestPeer{*tlv}.DisplayedFlameTracks();
            if (tracks.size() < 3) ctx->Yield(2);
        }
        if (tracks.size() < 3)
        {
            ctx->LogWarning("SKIP: need three displayed tracks for range selection");
            return;
        }

        std::vector<uint64_t> rows;
        for (FlameTrackItem* track : tracks) rows.push_back(track->GetID());
        auto selected_count = [&]() {
            std::vector<uint64_t> ids;
            sel->GetSelectedTracks(ids);
            return ids.size();
        };

        sel->UnselectAllTracks();
        sel->ClickTrack(*tracks[0], rows, false, false);
        IM_CHECK(selected_count() == 1 && sel->IsTrackSelected(*tracks[0]));

        sel->ClickTrack(*tracks[2], rows, false, true);
        IM_CHECK(selected_count() == 3);
        IM_CHECK(sel->IsTrackSelected(*tracks[0]));
        IM_CHECK(sel->IsTrackSelected(*tracks[1]));
        IM_CHECK(sel->IsTrackSelected(*tracks[2]));

        sel->ClickTrack(*tracks[1], rows, true, false);
        IM_CHECK(selected_count() == 2 && !sel->IsTrackSelected(*tracks[1]));
        sel->ClickTrack(*tracks[2], rows, true, true);
        IM_CHECK(selected_count() == 3 && sel->IsTrackSelected(*tracks[1]));

        sel->UnselectAllTracks();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_track_details_populates_on_select");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        AnalysisView* av = TraceViewTestPeer{*tv}.AnalysisViewPtr();
        IM_CHECK(av != nullptr);
        if (av == nullptr) return;
        TrackDetails* td = AnalysisViewTestPeer{*av}.TrackDetailsPtr();
        IM_CHECK(td != nullptr);
        if (td == nullptr) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Tracks appear once the timeline's data fetch drains, so poll for a
        // displayed flame track before reaching in for one to select.
        FlameTrackItem* track = nullptr;
        for (int i = 0; i < 60 && track == nullptr; i++)
        {
            std::vector<FlameTrackItem*> flames =
                TimelineViewTestPeer{*tlv}.DisplayedFlameTracks();
            if (!flames.empty()) { track = flames.front(); break; }
            ctx->Yield(2);
        }
        if (track == nullptr)
        {
            ctx->LogWarning("SKIP: no displayed flame track to select");
            return;
        }
        const uint64_t track_id = track->GetID();

        // Selection dispatches async through EventManager, so poll after every drive.
        // The reused process may carry a prior test's selection, so reset first.
        sel->UnselectAllTracks();
        for (int i = 0; i < 60 && TrackDetailsTestPeer{*td}.DetailCount() != 0; i++) ctx->Yield(2);
        IM_CHECK(TrackDetailsTestPeer{*td}.DetailCount() == 0);

        // Select that exact track by identity, the same call a track-header click makes.
        sel->SelectTrack(*track);
        for (int i = 0; i < 60 && TrackDetailsTestPeer{*td}.DetailCount() == 0; i++) ctx->Yield(2);
        IM_CHECK(TrackDetailsTestPeer{*td}.DetailCount() == 1);
        IM_CHECK(TrackDetailsTestPeer{*td}.HasTrack(track_id));

        sel->UnselectTrack(*track);
        for (int i = 0; i < 60 && TrackDetailsTestPeer{*td}.DetailCount() != 0; i++) ctx->Yield(2);
        IM_CHECK(TrackDetailsTestPeer{*td}.DetailCount() == 0);

        // Leave a clean selection for following tests.
        sel->UnselectAllTracks();
        ctx->Yield(2);
    };

    // The sidebar projects the model's topology tree into its rows, and the
    // timeline derives "sort by topology" from that same tree. Both are built
    // after the load drains, so poll rather than assuming the first frame.
    t = IM_REGISTER_TEST(e, "app", "sys_sidebar_topology_tree_populates");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        SideBar* sb = TraceViewTestPeer{*tv}.SideBarPtr();
        IM_CHECK(sb != nullptr);
        if (sb == nullptr) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        for (int i = 0; i < 60 && SideBarTestPeer{*sb}.LeafCount() == 0; i++) ctx->Yield(2);
        IM_CHECK(SideBarTestPeer{*sb}.HasTree());

        const size_t track_count = TimelineViewTestPeer{*tlv}.TrackCount();
        IM_CHECK(track_count > 0);
        if (track_count == 0) return;

        // Every row must name a real track. A leaf carries a track id, so a stale
        // or unbound one would silently render an empty row.
        const std::vector<uint64_t> leaf_ids = SideBarTestPeer{*sb}.LeafTrackIds();
        IM_CHECK(!leaf_ids.empty());
        const TimelineModel& tlm = tv->GetDataProvider()->DataModel().GetTimeline();
        for (uint64_t track_id : leaf_ids)
        {
            IM_CHECK(tlm.GetTrack(track_id) != nullptr);
        }

        // And the converse: every track needs a row. A typed track whose topology
        // node is missing must still land under Uncategorized, not disappear.
        std::vector<uint64_t> placed = leaf_ids;
        std::sort(placed.begin(), placed.end());
        placed.erase(std::unique(placed.begin(), placed.end()), placed.end());
        for (const TrackInfo* track : tlm.GetTrackList())
        {
            IM_CHECK(track != nullptr);
            if (track == nullptr) continue;
            IM_CHECK(std::binary_search(placed.begin(), placed.end(), track->id));
        }

        // The topology sort is only applied if it is a full permutation of the
        // current tracks, so a partial order would silently fall back to Default.
        const std::vector<uint64_t> topology_order = TimelineViewTestPeer{*tlv}.TopologyOrder();
        IM_CHECK_EQ(topology_order.size(), track_count);
        {
            std::vector<uint64_t> unique_order = topology_order;
            std::sort(unique_order.begin(), unique_order.end());
            unique_order.erase(std::unique(unique_order.begin(), unique_order.end()),
                               unique_order.end());
            IM_CHECK_EQ(unique_order.size(), topology_order.size());
        }

        // "Sort by topology" must reproduce the sidebar's row order: both walk the
        // same tree, and both append what the tree does not cover (Uncategorized)
        // in track-list order. Compared against the sidebar's rows reduced to
        // first appearance, since a queue is drawn under its processor and again
        // under each stream.
        std::vector<uint64_t>        rows;
        std::unordered_set<uint64_t> seen_rows;
        rows.reserve(leaf_ids.size());
        for (uint64_t track_id : leaf_ids)
        {
            if (seen_rows.insert(track_id).second) rows.push_back(track_id);
        }
        IM_CHECK_EQ(rows.size(), topology_order.size());
        for (size_t i = 0; i < rows.size() && i < topology_order.size(); i++)
        {
            IM_CHECK_EQ(rows[i], topology_order[i]);
        }

        // Node rows ascend by id, and the rank behind the node labels and colors
        // is that row position, so the two cannot drift apart.
        const std::vector<TopologyNode*>& topo_nodes =
            tv->GetDataProvider()->DataModel().GetTopology().GetNodes();
        for (size_t i = 0; i < topo_nodes.size(); i++)
        {
            IM_CHECK(topo_nodes[i] != nullptr);
            if (topo_nodes[i] == nullptr) continue;
            if (i > 0) IM_CHECK(topo_nodes[i - 1]->GetId() < topo_nodes[i]->GetId());
            IM_CHECK_EQ(static_cast<const NodeInfo*>(topo_nodes[i])->display_index, i + 1);
        }
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_measure_tool");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        MeasurementController* mc = TraceViewTestPeer{*tv}.MeasurementControllerPtr();
        IM_CHECK(mc != nullptr);
        if (mc == nullptr) return;

        // Two distinct timestamps inside the trace's visible range; the measured
        // span between them must be > 0.
        const ViewCoords coords = tlv->GetViewCoords();
        const double     span   = coords.v_max_x - coords.v_min_x;
        IM_CHECK(span > 0.0);
        if (span <= 0.0) return;
        const double t0 = coords.v_min_x + span * 0.25;
        const double t1 = coords.v_min_x + span * 0.75;

        // Clear to a known baseline: measurement state persists on the TraceView
        // across tests in the reused process.
        mc->ExitMeasurementMode();
        mc->ClearMeasurement();
        ctx->Yield(2);
        IM_CHECK(mc->IsMeasurementMode() == false);

        // Enter mode and place both points via the same controller calls the menu
        // item and freehand click handler drive.
        mc->EnterMeasurementMode();
        mc->SetFreehandMeasurementPoint(t0);
        mc->SetFreehandMeasurementPoint(t1);
        ctx->Yield(2);

        // Capture observation, restore, THEN assert: IM_CHECK early-returns on
        // failure, so leaving measurement mode active would leak into later tests.
        const MeasurementState state = mc->GetMeasurementState();
        const double duration =
            std::fabs(mc->GetEffectiveTimestamp(1) - mc->GetEffectiveTimestamp(0));

        mc->ExitMeasurementMode();
        mc->ClearMeasurement();
        ctx->Yield(2);
        const bool inactive_after = (mc->IsMeasurementMode() == false);

        IM_CHECK(state == MeasurementState::kComplete);
        IM_CHECK(duration > 0.0);
        IM_CHECK(inactive_after);
    };

    // AIPROFVIS-333: dragging the Description-column splitter must
    // resize the sidebar without panning the timeline.
    t = IM_REGISTER_TEST(e, "app", "sys_splitter_resize_no_pan");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->SetRef("Main Window");
        ctx->Yield(3);

        auto tpt = tlv->GetTransform();
        IM_CHECK(tpt != nullptr);
        if (tpt == nullptr) return;
        const double range = tpt->GetRangeX();
        IM_CHECK(range > 0.0);
        if (range <= 0.0) return;

        // Restore before the asserts. IM_CHECK returns on failure, so a trailing
        // restore would leak state into later tests on abort.
        const float  orig_zoom    = tpt->GetZoom();
        const double orig_offset  = tpt->GetViewTimeOffsetNs();
        const float  orig_sidebar = TimelineViewTestPeer{*tlv}.SidebarSize();

        auto restore = [&]()
        {
            tpt->SetZoom(orig_zoom);
            tpt->SetViewTimeOffsetNs(orig_offset);
            TimelineViewTestPeer{*tlv}.SetSidebarSize(orig_sidebar);
        };

        // At zoom 1 the view spans the full range and any pan offset clamps to 0,
        // so the bug is invisible; zoom in to create pan headroom.
        //
        // SetZoom applies only the min bound; the max clamp (range/graph_size_x)
        // runs at render in ComputePixelMapping. So read the effective zoom back
        // after a Yield, center the offset on that, Yield again, then read the
        // achieved offset: if the clamp left no headroom, skip instead of false-green.
        tpt->SetZoom(4.0f);
        ctx->Yield(3);
        const float  zoom    = tpt->GetZoom();
        const double max_off = range - range / static_cast<double>(zoom);
        tpt->SetViewTimeOffsetNs(max_off * 0.5);
        ctx->Yield(3);
        const double achieved_off = tpt->GetViewTimeOffsetNs();
        if (achieved_off <= range * 1e-6)
        {
            restore();
            ctx->LogWarning("SKIP: zoom clamped, no pan headroom to detect the bug");
            return;
        }

        const char* splitter_ref = "**/##MovePositionLineVert";
        if (!ctx->ItemExists(splitter_ref))
        {
            restore();
            ctx->LogWarning("SKIP: description-column splitter not present");
            return;
        }

        const float  sidebar_before = TimelineViewTestPeer{*tlv}.SidebarSize();
        const double v_min_before   = tlv->GetViewCoords().v_min_x;

        ctx->ItemDragWithDelta(splitter_ref, ImVec2(40.0f, 0.0f));
        ctx->Yield(3);

        const float  sidebar_after = TimelineViewTestPeer{*tlv}.SidebarSize();
        const double v_min_after   = tlv->GetViewCoords().v_min_x;
        const double eps           = range * 1e-4;

        restore();
        ctx->Yield(2);

        // Guard: the drag must have resized the sidebar, else the pan check is vacuous.
        IM_CHECK(sidebar_after > sidebar_before);

        // The defect: resizing shifts the timeline min-x; correct behavior holds it.
        IM_CHECK(std::fabs(v_min_after - v_min_before) <= eps);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_timeline_track_expand_collapse");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;

        ctx->Yield(3);

        // Expanding only changes height when the track has enough levels for its
        // expanded height to exceed the default; find a flame track for which that
        // holds so the height assertion is meaningful.
        FlameTrackItem* flame = nullptr;
        for (FlameTrackItem* candidate : TimelineViewTestPeer{*tlv}.DisplayedFlameTracks())
        {
            FlameTrackItemTestPeer peer{*candidate};
            const float level_h = peer.LevelHeight();
            if (level_h > 0.0f &&
                peer.ExpandedTrackHeight() > peer.DefaultTrackHeight())
            {
                flame = candidate;
                break;
            }
        }
        if (flame == nullptr)
        {
            ctx->LogWarning("SKIP: no flame track deep enough for expand to change height");
            return;
        }

        FlameTrackItemTestPeer peer{*flame};
        const bool  orig_expanded = peer.IsExpanded();
        const float orig_height   = flame->GetTrackHeight();

        // The expand/collapse arrow sits in a meta area with no stable ref, so
        // drive the same side effect the button triggers. Force a collapsed
        // baseline, then expand, capturing both states.
        peer.SetExpanded(false);
        ctx->Yield(2);
        const bool  collapsed_state  = peer.IsExpanded();
        const float collapsed_height = flame->GetTrackHeight();

        peer.SetExpanded(true);
        ctx->Yield(2);
        const bool  expanded_state  = peer.IsExpanded();
        const float expanded_height = flame->GetTrackHeight();

        // Restore original state + exact height so later tests see the same layout.
        peer.SetExpanded(orig_expanded);
        peer.SetTrackHeight(orig_height);
        ctx->Yield(2);
        const bool  restored_state  = peer.IsExpanded();
        const float restored_height = flame->GetTrackHeight();

        IM_CHECK(collapsed_state == false);
        IM_CHECK(expanded_state == true);
        IM_CHECK(expanded_height != collapsed_height);
        IM_CHECK(restored_state == orig_expanded);
        IM_CHECK(restored_height == orig_height);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_stacked_event_select_distinct");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // Hide the Summary window so it doesn't sit over the timeline and catch
        // the bar clicks below.
        ShowSummaryGuard summary_guard;
        SettingsManager::GetInstance().GetAppWindowSettings().show_summary = false;
        ctx->Yield(2);

        // Start from an empty selection. Selection is async, so yield first.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(3);
        std::vector<uint64_t> ids;
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.empty());

        // Look for a stacked, overlapping pair of bars to click. Scan every
        // flame track, since the first one may not contain such a pair.
        ctx->Yield(3);
        ImVec2 a(0.0f, 0.0f), b(0.0f, 0.0f);
        bool   have_targets = false;
        for (FlameTrackItem* flame : TimelineViewTestPeer{*tlv}.DisplayedFlameTracks())
        {
            if (flame == nullptr) continue;
            const unsigned int flame_window_id = FlameTrackItemTestPeer{*flame}.FlameWindowId();
            if (TwoStackedEventScreenCenters(ctx, flame_window_id, a, b))
            {
                have_targets = true;
                break;
            }
        }
        if (!have_targets)
        {
            ctx->LogWarning("SKIP: no lane with overlapping stacked events to disambiguate");
            return;
        }

        // Click the first bar and wait for the selection to settle on one event.
        ctx->MouseMoveToPos(a);
        ctx->MouseClick(0);
        for (int i = 0; i < 60 && ids.size() != 1; i++)
        {
            ctx->Yield(2);
            ids.clear();
            sel->GetSelectedEvents(ids);
        }
        IM_CHECK(ids.size() == 1);
        if (ids.size() != 1) return;
        const uint64_t id_a = ids.front();

        // Click the second bar. A plain click replaces the selection, so wait
        // for it to land on a single event other than the first. The loop is
        // bounded so that if the selection never changes off the first event,
        // it falls through to the assertion below instead of spinning forever.
        ctx->MouseMoveToPos(b);
        ctx->MouseClick(0);
        ids.clear();
        sel->GetSelectedEvents(ids);
        for (int i = 0; i < 60 && (ids.size() != 1 || ids.front() == id_a); i++)
        {
            ctx->Yield(2);
            ids.clear();
            sel->GetSelectedEvents(ids);
        }
        IM_CHECK(ids.size() == 1);
        if (ids.size() != 1) return;
        const uint64_t id_b = ids.front();

        // Clicking two different stacked bars must select two different events.
        IM_CHECK(id_a != id_b);

        // Leave a clean selection for following tests.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(2);
        ids.clear();
        sel->GetSelectedEvents(ids);
        IM_CHECK(ids.empty());
    };

    t           = IM_REGISTER_TEST(e, "app", "sys_timeline_wheel_scroll_zoom_and_pan");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if(!tv)
        {
            return;
        }
        TimelineView* tlv = TraceViewTestPeer{ *tv }.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        ShowSummaryGuard summary_guard;
        SettingsManager& settings                    = SettingsManager::GetInstance();
        settings.GetAppWindowSettings().show_summary = false;
        reset_timeline_view(*tv, *tlv);
        ctx->Yield(3);

        const TimelineViewTestPeer peer{ *tlv };
        ImGuiWindow*               fv = ImGui::FindWindowByID(peer.FirstFlameWindowId());
        IM_CHECK(fv != nullptr);
        const bool  can_scroll = peer.MaxYScroll() > 0.0f;
        const float width      = fv->Size.x;
        // An off-center anchor catches zooming around the viewport center.
        const float  cursor_x = width * 0.25f;
        const ImVec2 graph(fv->Pos.x + cursor_x, fv->Pos.y + fv->Size.y * 0.5f);
        const ImVec2 description(fv->Pos.x - peer.SidebarSize() * 0.5f, graph.y);
        ctx->MouseMoveToPos(graph);

        const auto wheel = [ctx, tlv](float delta, ImGuiKeyChord mods = ImGuiKey_None) {
            if(mods != ImGuiKey_None)
            {
                ctx->KeyDown(mods);
            }
            ctx->MouseWheelY(delta);
            if(mods != ImGuiKey_None)
            {
                ctx->KeyUp(mods);
            }
            ctx->Yield(3);
            return tlv->GetViewCoords();
        };

        bool&      wheel_zooms = settings.GetUserSettings().display_settings.wheel_zooms;
        const bool original    = wheel_zooms;
        wheel_zooms            = false;
        const auto       tpt   = tlv->GetTransform();
        const ViewCoords initial  = tlv->GetViewCoords();
        const double     anchor   = tpt->PixelToTime(cursor_x);
        const ViewCoords zoomed   = wheel(1.0f, ImGuiMod_Ctrl);
        const float      anchor_x = tpt->TimeToPixel(anchor);
        const ViewCoords scrolled = wheel(-1.0f);
        const ViewCoords left     = wheel(1.0f, ImGuiMod_Shift);

        wheel_zooms                      = true;
        const double     legacy_anchor   = tpt->PixelToTime(cursor_x);
        const ViewCoords legacy          = wheel(1.0f);
        const float      legacy_anchor_x = tpt->TimeToPixel(legacy_anchor);
        const ViewCoords right           = wheel(-1.0f, ImGuiMod_Shift);
        ctx->MouseMoveToPos(description);
        const ViewCoords over_description = wheel(1.0f);
        wheel_zooms                       = original;

        ctx->MouseMoveToPos(graph);
        ctx->MouseDragWithDelta(ImVec2(width * 0.2f, 0.0f));
        ctx->Yield(3);
        const ViewCoords dragged = tlv->GetViewCoords();
        reset_timeline_view(*tv, *tlv);
        ctx->Yield(3);

        constexpr float PIXEL_TOLERANCE = 1.0f;
        constexpr float ZOOM_TOLERANCE  = 0.0001f;
        IM_CHECK(zoomed.z > initial.z);
        IM_CHECK(std::abs(anchor_x - cursor_x) < PIXEL_TOLERANCE);
        IM_CHECK(std::abs(zoomed.y - initial.y) < PIXEL_TOLERANCE);
        IM_CHECK(std::abs(scrolled.z - zoomed.z) < ZOOM_TOLERANCE);
        IM_CHECK(!can_scroll || scrolled.y > zoomed.y);
        IM_CHECK(left.v_min_x < scrolled.v_min_x);
        IM_CHECK(std::abs(left.z - scrolled.z) < ZOOM_TOLERANCE);
        IM_CHECK(legacy.z > left.z);
        IM_CHECK(std::abs(legacy_anchor_x - cursor_x) < PIXEL_TOLERANCE);
        IM_CHECK(right.v_min_x > legacy.v_min_x);
        IM_CHECK(std::abs(right.z - legacy.z) < ZOOM_TOLERANCE);
        IM_CHECK(std::abs(right.y - scrolled.y) < PIXEL_TOLERANCE);
        IM_CHECK(std::abs(over_description.z - right.z) < ZOOM_TOLERANCE);
        IM_CHECK(std::abs(over_description.y - initial.y) < PIXEL_TOLERANCE);
        IM_CHECK(dragged.v_min_x < over_description.v_min_x);
        IM_CHECK(!tv->GetTimelineSelection()->HasValidTimeRangeSelection());
    };

    t           = IM_REGISTER_TEST(e, "app", "common_timeline_event_order");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        const auto event = [](uint64_t id, double start, uint32_t level, uint32_t count) {
            TraceEvent value{};
            value.m_id.uuid     = id;
            value.m_start_ts    = start;
            value.m_level       = level;
            value.m_child_count = count;
            return value;
        };
        // Unsorted input, two siblings with the same start and depth, a
        // parent starting with them, and a combined box before the last event.
        const std::vector<TraceEvent> events{ event(4, 10, 1, 1), event(2, 20, 0, 1),
                                              event(5, 10, 0, 1), event(1, 15, 0, 2),
                                              event(3, 10, 1, 1) };
        const auto                    adjacent = [&events](size_t index, bool forward) {
            return TimelineViewTestPeer::AdjacentEvent(events, events[index], forward);
        };
        IM_CHECK(adjacent(2, false) == nullptr);
        IM_CHECK(adjacent(2, true) == &events[4]);
        IM_CHECK(adjacent(4, true) == &events[0]);
        IM_CHECK(adjacent(0, false) == &events[4]);
        IM_CHECK(adjacent(0, true) == &events[1]);
        IM_CHECK(adjacent(1, false) == &events[0]);
        IM_CHECK(adjacent(1, true) == nullptr);
    };

    t           = IM_REGISTER_TEST(e, "app", "sys_timeline_next_prev_event_hotkeys");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if(!tv)
        {
            return;
        }
        TimelineView* tlv = TraceViewTestPeer{ *tv }.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        reset_timeline_view(*tv, *tlv);
        sel->UnselectAllEvents();
        ctx->Yield(3);

        // Determine the exact pair independently of the navigation code. Raw
        // track pointers are only valid until the next frame.
        const TimelineModel& model    = tv->GetDataProvider()->DataModel().GetTimeline();
        uint64_t             track_id = TimelineSelection::INVALID_SELECTION_ID;
        std::vector<std::tuple<double, uint32_t, uint64_t>> singles;
        for(FlameTrackItem* track : TimelineViewTestPeer{ *tlv }.DisplayedFlameTracks())
        {
            const auto* data = dynamic_cast<const RawTrackEventData*>(
                model.GetTrackData(track->GetID()));
            if(!data || !data->AllDataReady())
            {
                continue;
            }
            singles.clear();
            for(const TraceEvent& event : data->GetData())
            {
                if(event.m_child_count <= 1)
                {
                    singles.emplace_back(event.m_start_ts, event.m_level,
                                         event.m_id.uuid);
                }
            }
            if(singles.size() >= 2)
            {
                track_id = track->GetID();
                break;
            }
        }
        IM_CHECK(track_id != TimelineSelection::INVALID_SELECTION_ID);
        std::sort(singles.begin(), singles.end());
        const uint64_t first  = std::get<2>(singles[0]);
        const uint64_t second = std::get<2>(singles[1]);

        // Ctrl-deselect the newest event. An older selection, if present,
        // must not take precedence over the first event of the pair.
        if(singles.size() > 2)
        {
            sel->SelectTrackEvent(track_id, std::get<2>(singles.back()));
        }
        sel->SelectTrackEvent(track_id, first);
        sel->SelectTrackEvent(track_id, second);
        sel->UnselectTrackEvent(track_id, second);
        uint64_t   anchor_track = 0;
        uint64_t   anchor_event = 0;
        const bool anchored     = sel->GetLastSelectedEvent(anchor_track, anchor_event);
        ctx->Yield(3);
        ctx->WindowFocus("Main Window");
        ctx->KeyPress(ImGuiKey_Period);
        ctx->Yield(3);
        std::vector<uint64_t> after_next;
        sel->GetSelectedEvents(after_next);

        sel->SelectTrackEvent(track_id, first);
        sel->UnselectTrackEvent(track_id, first);
        ctx->KeyPress(ImGuiKey_Comma);
        ctx->Yield(3);
        std::vector<uint64_t> after_prev;
        sel->GetSelectedEvents(after_prev);

        // Going past the first event must neither wrap nor clear it.
        ctx->KeyPress(ImGuiKey_Comma);
        ctx->Yield(3);
        const bool kept_first = sel->EventSelected(first);
        sel->UnselectAllEvents();
        reset_timeline_view(*tv, *tlv);
        ctx->Yield(2);

        IM_CHECK(anchored && anchor_track == track_id && anchor_event == first);
        IM_CHECK(after_next.size() == 1 && after_next.front() == second);
        IM_CHECK(after_prev.size() == 1 && after_prev.front() == first);
        IM_CHECK(kept_first);
        IM_CHECK(!sel->GetLastSelectedEvent(anchor_track, anchor_event));
    };

    t = IM_REGISTER_TEST(e, "app", "sys_shared_db_open_dedups_and_switches");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        namespace fs = std::filesystem;

        AppWindow* app = AppWindow::GetInstance();
        IM_CHECK(app != nullptr);
        if (app == nullptr) return;

        // Construct before opening anything so the guard captures the startup
        // tab set as the state to restore.
        TabStateGuard tab_guard(ctx, AppWindowTestPeer{*app}.TabContainerPtr());

        // Sample dbs resolve relative to the working directory (the repo root).
        // Skip if either is missing.
        auto resolve_sample = [](const char* rel) -> std::string {
            fs::path p(rel);
            if (!fs::exists(p)) return std::string();
            return fs::weakly_canonical(p).string();
        };
        const std::string db_a = resolve_sample("sample/rocpd-transpose.db");
        const std::string db_b = resolve_sample("sample/rocprof_compute_23ed6f36.db");
        if (db_a.empty() || db_b.empty())
        {
            ctx->LogWarning("SKIP: sample dbs (rocpd-transpose.db / rocprof_compute_23ed6f36.db) not found");
            return;
        }

        // A project's id is its source-db path, so a .db and a .rpv that point
        // at that same .db share one id.
        const std::string id_a = db_a;
        const std::string id_b = db_b;

        // Open DB_A; afterward its project must exist.
        app->OpenFile(db_a);
        ctx->Yield(3);
        IM_CHECK(app->GetProject(id_a) != nullptr);

        // Open DB_B as a second, active tab so the later switch back to DB_A is
        // actually observable.
        app->OpenFile(db_b);
        ctx->Yield(3);
        IM_CHECK(app->GetProject(id_b) != nullptr);
        IM_CHECK(app->GetCurrentProject() != nullptr);
        if (app->GetCurrentProject() == nullptr) return;
        IM_CHECK(app->GetCurrentProject()->GetID() == id_b);

        // Write a temp .rpv pointing at DB_A by absolute path, so it resolves
        // back to DB_A's id no matter where the .rpv lives. Escape the path so
        // the JSON stays valid.
        const fs::path rpv_path = fs::temp_directory_path() / "rocprofvis_shared_db_dedup.rpv";
        std::string escaped;
        for (char c : db_a)
        {
            if (c == '\\' || c == '"') escaped.push_back('\\');
            escaped.push_back(c);
        }
        {
            std::ofstream out(rpv_path);
            IM_CHECK(out.is_open());
            if (!out.is_open()) return;
            out << "{\"general\": {\"version\": \"1.0\", \"trace_path\": \""
                << escaped << "\"}}";
        }

        app->OpenFile(rpv_path.string());
        ctx->Yield(3);

        // Opening the .rpv must switch back to the existing DB_A tab instead of
        // opening a duplicate.
        IM_CHECK(app->GetCurrentProject() != nullptr);
        if (app->GetCurrentProject() == nullptr) return;
        IM_CHECK(app->GetCurrentProject()->GetID() == id_a);

        // No project should be keyed at the .rpv path itself.
        IM_CHECK(app->GetProject(rpv_path.string()) == nullptr);

        // Remove the temp .rpv and dismiss the dedup popup so it can't cover
        // later tests. tab_guard restores the tab set on scope exit.
        std::error_code ec;
        fs::remove(rpv_path, ec);
        ctx->PopupCloseAll();
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_measurement_clear_button");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        MeasurementController* mc = TraceViewTestPeer{*tv}.MeasurementControllerPtr();
        IM_CHECK(mc != nullptr);
        if (mc == nullptr) return;

        // Two distinct timestamps inside the visible range to form a measurement.
        const ViewCoords coords = tlv->GetViewCoords();
        const double     span   = coords.v_max_x - coords.v_min_x;
        IM_CHECK(span > 0.0);
        if (span <= 0.0) return;
        const double t0 = coords.v_min_x + span * 0.25;
        const double t1 = coords.v_min_x + span * 0.75;

        // Baseline: measurement state persists on the TraceView across tests in the
        // reused process. Reset to inactive with no points; this also guarantees the
        // "Measure" entry button is the one rendered (Exit/Clear render only in mode).
        mc->ExitMeasurementMode();
        mc->ClearMeasurement();
        ctx->Yield(2);
        IM_CHECK(mc->IsMeasurementMode() == false);

        ctx->SetRef("Main Window");

        // Enter measurement mode with a real click on the toolbar "Measure" button
        // (PushID("measure_start") + Button("Measure")).
        ctx->ItemClick("**/measure_start/Measure");
        ctx->Yield(2);
        IM_CHECK(mc->IsMeasurementMode() == true);
        if (mc->IsMeasurementMode() == false) return;

        // Place two points via the same controller call the freehand click handler
        // drives; headless bar clicks don't reach the flame track's deferred-click
        // measurement path reliably. The button under test (Clear) is a real click.
        mc->SetFreehandMeasurementPoint(t0);
        mc->SetFreehandMeasurementPoint(t1);
        ctx->Yield(2);
        const MeasurementState placed_state = mc->GetMeasurementState();

        // Clear with a real click on the toolbar "Clear" button (renders only once a
        // point exists). ClearMeasurement keeps mode active but drops both points.
        ctx->ItemClick("**/Clear");
        ctx->Yield(2);

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, so leaving
        // measurement mode active would leak into later tests.
        const MeasurementState cleared_state = mc->GetMeasurementState();
        const bool no_points = !mc->GetPoint(0).valid && !mc->GetPoint(1).valid;

        mc->ExitMeasurementMode();
        mc->ClearMeasurement();
        ctx->Yield(2);
        const bool inactive_after = (mc->IsMeasurementMode() == false);

        IM_CHECK(placed_state == MeasurementState::kComplete);
        IM_CHECK(cleared_state == MeasurementState::kWaitingForFirst);
        IM_CHECK(no_points);
        IM_CHECK(inactive_after);
    };

    // AIPROFVIS-117: deselecting one of several selected tracks left the Event
    // Table showing the old row set.
    t = IM_REGISTER_TEST(e, "app", "sys_event_table_updates_on_track_deselect");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        DataProvider* dp = tv->GetDataProvider();
        IM_CHECK(dp != nullptr);
        if (dp == nullptr) return;

        AppWindowSettings& settings = SettingsManager::GetInstance().GetAppWindowSettings();
        const bool prev_details_panel = settings.show_details_panel;
        settings.show_details_panel   = true;
        tv->SetAnalysisViewVisibility(true);

        // Selection is driven by clicking sidebar rows, so the panel has to stay up.
        const bool prev_sidebar = settings.show_sidebar;
        settings.show_sidebar   = true;
        tv->SetSidebarViewVisibility(true);

        // A prior test may have left a time range. The table fetch is bounded by it,
        // so clear it for the measurement and put it back in restore().
        double     prev_range_start = 0.0;
        double     prev_range_end   = 0.0;
        const bool had_range = sel->GetSelectedTimeRange(prev_range_start, prev_range_end);

        // Track selection dispatches through EventManager on a later frame, and the
        // table refetch it triggers is async, so every drive is followed by this.
        auto drain = [&]() {
            ctx->Yield(3);
            for (int polls = 0; polls < 120 &&
                 dp->IsRequestPending(DataProvider::EVENT_TABLE_REQUEST_ID); polls++)
                ctx->Yield(2);
            ctx->Yield(5);
        };
        auto row_count = [&]() -> uint64_t {
            return dp->DataModel().GetTables().GetTableTotalRowCount(TableType::kEventTable);
        };
        auto restore = [&]() {
            sel->UnselectAllTracks();
            if (had_range) sel->SelectTimeRange(prev_range_start, prev_range_end);
            else           sel->ClearTimeRange();
            ctx->Yield(3);
            settings.show_details_panel = prev_details_panel;
            tv->SetAnalysisViewVisibility(prev_details_panel);
            settings.show_sidebar = prev_sidebar;
            tv->SetSidebarViewVisibility(prev_sidebar);
            ctx->Yield(2);
        };

        // Tracks appear once the timeline's data fetch drains.
        std::vector<FlameTrackItem*> flames;
        for (int i = 0; i < 60 && flames.empty(); i++)
        {
            flames = TimelineViewTestPeer{*tlv}.DisplayedFlameTracks();
            if (flames.empty()) ctx->Yield(2);
        }
        if (flames.empty())
        {
            restore();
            ctx->LogWarning("SKIP: no displayed flame track to select");
            return;
        }

        sel->UnselectAllTracks();
        sel->ClearTimeRange();
        drain();

        // Every select and deselect below is a Ctrl-click on the track's sidebar
        // row, so the same click selects an unselected track and deselects a
        // selected one.
        ImGuiWindow* sidebar = FindSidebarWindow(ctx);
        if (sidebar == nullptr) restore();
        IM_CHECK(sidebar != nullptr);
        SetRefWindow(ctx, sidebar);
        ImGuiTestItemList sidebar_items;
        ctx->GatherItems(&sidebar_items, "");

        // Resolve every candidate's row up front. If none resolves, the sidebar
        // could not be driven at all, a broken click path rather than a thin trace,
        // so fail here instead of falling through to the data-shortage SKIP below.
        std::vector<ImGuiID> buttons(flames.size(), 0);
        size_t               resolved = 0;
        for (size_t i = 0; i < flames.size(); i++)
        {
            buttons[i] = TrackButtonId(sidebar_items, flames[i]->GetName());
            if (buttons[i] != 0) resolved++;
        }
        if (resolved == 0) restore();
        IM_CHECK(resolved > 0);

        // Only tracks the Event Table actually draws rows from can produce a
        // deselect delta. The table unions per-track row sets that are disjoint by
        // construction, so dropping a track whose own contribution is non-empty must
        // change the total. Measuring each candidate alone is what rules out a false
        // pass from picking a B that contributes nothing (a non-event track, or an
        // event track with no events in range), where count_A == count_AB and the
        // assertion below would hold even with the bug present.
        FlameTrackItem* track_a  = nullptr;
        FlameTrackItem* track_b  = nullptr;
        ImGuiID         button_a = 0;
        ImGuiID         button_b = 0;
        const size_t    kMaxCandidates = 12;
        for (size_t i = 0; i < flames.size() && i < kMaxCandidates && track_b == nullptr; i++)
        {
            if (buttons[i] == 0) continue;
            CtrlClick(ctx, buttons[i]);
            drain();
            // Two same-named tracks resolve to one row, so a click lands on only one
            // of them. The selection model says which, and only then is the count
            // that track's own total.
            const uint64_t rows = sel->IsTrackSelected(*flames[i]) ? row_count() : 0;
            CtrlClick(ctx, buttons[i]);  // same button toggles the track back off
            drain();
            if (rows == 0) continue;
            if (track_a == nullptr) { track_a = flames[i]; button_a = buttons[i]; }
            else                    { track_b = flames[i]; button_b = buttons[i]; }
        }
        if (track_b == nullptr)
        {
            restore();
            ctx->LogWarning("SKIP: need two populated tracks to observe a deselect delta");
            return;
        }

        sel->UnselectAllTracks();
        drain();
        CtrlClick(ctx, button_a);
        drain();
        CtrlClick(ctx, button_b);
        drain();
        const uint64_t count_ab = row_count();

        CtrlClick(ctx, button_b);  // toggles B back off, leaving only A selected
        drain();
        const uint64_t count_a = row_count();

        // Capture, restore, THEN assert: IM_CHECK early-returns on failure, so a
        // leaked selection or open panel would follow into later tests.
        restore();

        IM_CHECK(count_ab > 0);
        IM_CHECK(count_a > 0);
        IM_CHECK(count_a != count_ab);
    };

    // Advanced Details "Aggregate": picking a group-by column and clicking Submit
    // re-runs the event-table query with a GROUP BY, collapsing raw rows into
    // grouped ones, so the total row count changes.
    t = IM_REGISTER_TEST(e, "app", "sys_event_table_aggregate_changes_rows");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        DataProvider* dp = tv->GetDataProvider();
        IM_CHECK(dp != nullptr);
        if (dp == nullptr) return;

        // The Event Table and its Aggregate controls only register with the Test
        // Engine while the Advanced Details panel renders, so force it open.
        const bool details_visible =
            SettingsManager::GetInstance().GetAppWindowSettings().show_details_panel;
        tv->SetAnalysisViewVisibility(true);

        // The table is filled by clicking sidebar rows, so that panel has to stay up.
        const bool sidebar_visible =
            SettingsManager::GetInstance().GetAppWindowSettings().show_sidebar;
        tv->SetSidebarViewVisibility(true);
        ctx->Yield(3);

        // Every drive re-queries the table asynchronously. Wait for the request to
        // be issued, drain it, then let the model settle before reading a count.
        auto drain_event_table = [&]()
        {
            ctx->Yield(3);
            for (int i = 0; i < 200 &&
                 dp->IsRequestPending(DataProvider::EVENT_TABLE_REQUEST_ID); i++)
                ctx->Yield(2);
            ctx->Yield(5);
        };
        auto restore = [&]()
        {
            sel->UnselectAllTracks();
            tv->SetAnalysisViewVisibility(details_visible);
            tv->SetSidebarViewVisibility(sidebar_visible);
            ctx->Yield(3);
        };

        // Only event ("flame") tracks feed the Event Table. Select them all so it
        // holds raw rows to aggregate.
        std::vector<FlameTrackItem*> flames;
        for (int i = 0; i < 60; i++)
        {
            flames = TimelineViewTestPeer{*tlv}.DisplayedFlameTracks();
            if (!flames.empty()) break;
            ctx->Yield(2);
        }
        if (flames.empty())
        {
            ctx->LogWarning("SKIP: no displayed flame track to fill the event table");
            restore();
            return;
        }
        sel->UnselectAllTracks();
        drain_event_table();

        // A missing sidebar is a broken click path, not a thin trace, so fail rather
        // than SKIP (the flame-track shortage above is the legitimate data SKIP).
        ImGuiWindow* sidebar = FindSidebarWindow(ctx);
        if (sidebar == nullptr) restore();
        IM_CHECK(sidebar != nullptr);
        SetRefWindow(ctx, sidebar);
        ImGuiTestItemList sidebar_items;
        ctx->GatherItems(&sidebar_items, "");

        // Fill the table by Ctrl-clicking each flame track's sidebar row. Same-named
        // rows share one button id and Ctrl-click toggles, so click the distinct ids
        // once each. A duplicate-named pair fills from one of the two, which still
        // holds raw rows to aggregate.
        std::vector<ImGuiID> track_buttons;
        for (FlameTrackItem* flame : flames)
        {
            const ImGuiID id = TrackButtonId(sidebar_items, flame->GetName());
            if (id == 0) continue;
            bool queued = false;
            for (ImGuiID q : track_buttons) queued = queued || (q == id);
            if (!queued) track_buttons.push_back(id);
        }
        if (track_buttons.empty())
        {
            ctx->LogWarning("SKIP: no flame track row button found in the sidebar");
            restore();
            return;
        }
        for (ImGuiID id : track_buttons) CtrlClick(ctx, id);
        drain_event_table();

        const TablesModel& tables = dp->DataModel().GetTables();
        const uint64_t rows_before = tables.GetTableTotalRowCount(TableType::kEventTable);
        if (rows_before == 0)
        {
            ctx->LogWarning("SKIP: event table is empty, nothing to aggregate");
            restore();
            return;
        }

        ctx->SetRef("Main Window");
        // ImGui::Combo() never reports its label to the Test Engine, so the
        // "**/##group_by" wildcard cannot resolve it. The combo and the Submit
        // button are added under the same table id stack, so hash the combo's
        // label over Submit's parent id to reach it.
        const ImGuiTestItemInfo submit =
            ctx->ItemInfo("**/Submit", ImGuiTestOpFlags_NoError);
        const ImGuiID group_by_id = ImHashStr("##group_by", 0, submit.ParentID);
        if (submit.ID == 0 || !ctx->ItemExists(group_by_id))
        {
            ctx->LogWarning("SKIP: Aggregate controls are not registered with the "
                            "Test Engine");
            restore();
            return;
        }

        // The options are Selectables in the combo popup, which DO carry labels.
        // "-- None --" is the ungrouped state we restore to; any other entry is a
        // groupable column, so take the first one.
        const char* none_label = "-- None --";
        ctx->ItemClick(group_by_id);
        ctx->Yield(3);
        ImGuiTestItemList options;
        ctx->GatherItems(&options, "//$FOCUSED");
        ImGuiID none_id   = 0;
        ImGuiID column_id = 0;
        for (int i = 0; i < options.GetSize(); i++)
        {
            if (strcmp(options[i]->DebugLabel, none_label) == 0)
                none_id = options[i]->ID;
            else if (column_id == 0)
                column_id = options[i]->ID;
        }
        if (none_id == 0 || column_id == 0)
        {
            ctx->LogWarning("SKIP: group-by combo popup offers no column to group on");
            ctx->PopupCloseAll();
            restore();
            return;
        }

        ctx->ItemClick(column_id);
        ctx->Yield(3);
        ctx->ItemClick("**/Submit");
        drain_event_table();

        const uint64_t rows_after = tables.GetTableTotalRowCount(TableType::kEventTable);

        // Restore BEFORE asserting: IM_CHECK early-returns on failure, and a live
        // group-by would leak into every later event-table test.
        ctx->ItemClick(group_by_id);
        ctx->Yield(3);
        ctx->ItemClick(none_id);
        ctx->Yield(3);
        ctx->ItemClick("**/Submit");
        drain_event_table();
        restore();

        IM_CHECK(rows_after != rows_before);
    };

    // A column filter that matches no rows keeps the header and filter row, and
    // must not size the scroll area as if the table had 2^64 rows.
    t = IM_REGISTER_TEST(e, "app", "sys_event_table_empty_filter_scroll");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        AnalysisView* av = TraceViewTestPeer{*tv}.AnalysisViewPtr();
        IM_CHECK(av != nullptr);
        if (av == nullptr) return;
        InfiniteScrollTable* table = AnalysisViewTestPeer{*av}.EventTablePtr();
        IM_CHECK(table != nullptr);
        if (table == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;
        DataProvider* dp = tv->GetDataProvider();
        IM_CHECK(dp != nullptr);
        if (dp == nullptr) return;
        InfiniteScrollTableTestPeer peer{*table};

        const bool details_visible =
            SettingsManager::GetInstance().GetAppWindowSettings().show_details_panel;
        tv->SetAnalysisViewVisibility(true);
        const bool sidebar_visible =
            SettingsManager::GetInstance().GetAppWindowSettings().show_sidebar;
        tv->SetSidebarViewVisibility(true);
        std::string tab_label;
        av->SelectTab("Event Table", tab_label);
        ctx->Yield(3);

        auto drain_event_table = [&]()
        {
            ctx->Yield(3);
            for (int i = 0; i < 200 &&
                 dp->IsRequestPending(DataProvider::EVENT_TABLE_REQUEST_ID); i++)
                ctx->Yield(2);
            ctx->Yield(5);
        };
        auto restore = [&]()
        {
            peer.SetColumnFilter("duration", "");
            drain_event_table();
            sel->UnselectAllTracks();
            tv->SetAnalysisViewVisibility(details_visible);
            tv->SetSidebarViewVisibility(sidebar_visible);
            ctx->Yield(3);
        };
        // Height of what this table's ImGui table window laid out last frame. A
        // runaway spacer overflows ImGui's float-to-int truncation of the content
        // size, so it shows up here as a huge or negative height, not as scroll.
        auto table_content_height = [&]() -> std::optional<float>
        {
            const std::string& name = peer.WidgetName();
            for (ImGuiWindow* w : ctx->UiContext->Windows)
            {
                if (!w->WasActive) continue;
                const char* found = strstr(w->Name, name.c_str());
                if (found && strstr(found, "/infinite_scroll_table_"))
                    return w->DC.CursorMaxPos.y - w->DC.CursorStartPos.y;
            }
            return std::nullopt;
        };

        std::vector<FlameTrackItem*> flames;
        for (int i = 0; i < 60; i++)
        {
            flames = TimelineViewTestPeer{*tlv}.DisplayedFlameTracks();
            if (!flames.empty()) break;
            ctx->Yield(2);
        }
        if (flames.empty())
        {
            ctx->LogWarning("SKIP: no displayed flame track to fill the event table");
            restore();
            return;
        }
        sel->UnselectAllTracks();
        drain_event_table();

        ImGuiWindow* sidebar = FindSidebarWindow(ctx);
        if (sidebar == nullptr) restore();
        IM_CHECK(sidebar != nullptr);
        SetRefWindow(ctx, sidebar);
        ImGuiTestItemList sidebar_items;
        ctx->GatherItems(&sidebar_items, "");
        ImGuiID button = 0;
        for (FlameTrackItem* flame : flames)
        {
            button = TrackButtonId(sidebar_items, flame->GetName());
            if (button != 0) break;
        }
        if (button == 0)
        {
            ctx->LogWarning("SKIP: no flame track row button found in the sidebar");
            restore();
            return;
        }
        CtrlClick(ctx, button);
        drain_event_table();

        const TablesModel& tables = dp->DataModel().GetTables();
        if (tables.GetTableTotalRowCount(TableType::kEventTable) == 0)
        {
            ctx->LogWarning("SKIP: event table is empty, nothing to filter out");
            restore();
            return;
        }
        if (!peer.FilterRowShown())
        {
            ctx->LogWarning("SKIP: event table is not in basic filter mode");
            restore();
            return;
        }

        const bool     filter_set = peer.SetColumnFilter("duration", "< 0");
        drain_event_table();
        const uint64_t rows_after = tables.GetTableTotalRowCount(TableType::kEventTable);
        const std::optional<float> content = table_content_height();
        const float row_height = ImGui::GetTextLineHeightWithSpacing();

        restore();

        IM_CHECK(filter_set);
        IM_CHECK(rows_after == 0);
        IM_CHECK(content.has_value());
        if (!content.has_value()) return;
        // Header plus filter row only.
        IM_CHECK_GE(*content, 0.0f);
        IM_CHECK_LT(*content, row_height * 10.0f);
    };

    t = IM_REGISTER_TEST(e, "app", "sys_event_search_multi_substring");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        EventSearch* es = TraceViewTestPeer{*tv}.EventSearchPtr();
        IM_CHECK(es != nullptr);
        if (es == nullptr) return;

        // Clear so the searched flag starts from a known baseline (the harness
        // reuses one process interactively).
        es->Clear();
        ctx->Yield(2);
        IM_CHECK(es->Searched() == false);

        // Quote-delimited segments make EventSearch::Search split the input into
        // several terms instead of one, which is the multi-term parse this test
        // covers. "hip" and "Launch" are both substrings of hipLaunchKernel (proven
        // searchable in this db by sys_event_search_finds_results), so the query is
        // non-empty even though the default options AND-combine the terms
        // (m_partial_matching defaults to false).
        // Type into the real search field. RenderEventSearch runs the search on the
        // frame the focused field sees Enter, so Enter is what issues the query.
        ctx->SetRef("Main Window");
        ctx->ItemInput("**/search_bar/##input_text_with_clear");
        ctx->KeyCharsReplaceEnter("\"hip\"\"Launch\"");
        ctx->Yield(2);
        IM_CHECK(es->Searched() == true);

        // The fetch is deferred. Let it drain (Update re-runs Search when the
        // request completes) before reading the result count.
        for (int i = 0; i < 60 && EventSearchTestPeer{*es}.RequestPending(); i++) ctx->Yield(2);
        ctx->Yield(5);
        IM_CHECK(EventSearchTestPeer{*es}.ResultCount() > 0);

        // The X button is the clear path. IconButton pushes the glyph as an id and
        // draws it as the button, so the ref ends in the glyph twice.
        const std::string clear_ref =
            std::string("**/search_bar/") + ICON_X_CIRCLED + "/" + ICON_X_CIRCLED;
        ctx->ItemClick(clear_ref.c_str());
        ctx->Yield(2);
    };

    // AIPROFVIS-297: opening a .rpv whose referenced trace is gone must fail with a
    // message naming the missing trace, and must not create a file at that path.
    // AppWindow::OpenFile discards the Project it built on a failed open, so the test
    // owns the Project and calls Open() directly to read the error off it.
    t = IM_REGISTER_TEST(e, "app", "sys_project_missing_source_db_error");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        namespace fs = std::filesystem;

        // Open() reports the failure through the app's message dialog.
        AppWindow* app = AppWindow::GetInstance();
        IM_CHECK(app != nullptr);
        if (app == nullptr) return;

        std::error_code ec;
        const fs::path missing_db = fs::temp_directory_path() / "rocprofvis_missing_source_zzq.db";
        fs::remove(missing_db, ec);
        IM_CHECK(!fs::exists(missing_db));

        // Write a temp .rpv referencing the missing db by absolute path, escaped so
        // the JSON stays valid.
        const fs::path rpv_path = fs::temp_directory_path() / "rocprofvis_missing_source.rpv";
        std::string escaped;
        for (char c : missing_db.string())
        {
            if (c == '\\' || c == '"') escaped.push_back('\\');
            escaped.push_back(c);
        }
        {
            std::ofstream out(rpv_path);
            IM_CHECK(out.is_open());
            if (!out.is_open()) return;
            out << "{\"general\": {\"version\": \"1.0\", \"trace_path\": \""
                << escaped << "\"}}";
        }

        Project     proj;
        std::string path   = rpv_path.string();
        const Project::OpenResult result = proj.Open(path);
        const std::string message = ProjectTestPeer{proj}.OpenErrorMessage();

        // OpenProject resolves the trace through weakly_canonical, so match the
        // message against the same form rather than the raw path.
        const std::string expected_path = fs::weakly_canonical(missing_db).string();

        // The guard that replaced the old open attempt: no empty db is left behind.
        const bool still_missing = !fs::exists(missing_db) && !fs::exists(expected_path);

        fs::remove(rpv_path, ec);

        // The failed Open queued an error dialog, which does not actually open until
        // the next Render. Yield so it opens, then close it, otherwise it leaks into
        // later tests and blocks their input.
        ctx->Yield(2);
        ctx->PopupCloseAll();
        ctx->Yield(2);

        IM_CHECK(result == Project::OpenResult::Failed);
        IM_CHECK(message.find(expected_path) != std::string::npos);
        IM_CHECK(still_missing);
    };

    // AIPROFVIS-703: a .rpv whose compare_files holds a non-string entry used to abort
    // the app inside jt::Json::getString(). It must fail as a corrupted project.
    t = IM_REGISTER_TEST(e, "app", "sys_project_malformed_compare_files_error");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        namespace fs = std::filesystem;

        AppWindow* app = AppWindow::GetInstance();
        IM_CHECK(app != nullptr);
        if (app == nullptr) return;

        const fs::path rpv_path =
            fs::temp_directory_path() / "rocprofvis_malformed_compare_files.rpv";
        {
            std::ofstream out(rpv_path);
            IM_CHECK(out.is_open());
            if (!out.is_open()) return;
            out << "{\"general\": {\"version\": \"1.0\", \"compare_files\": [1, 2]}}";
        }

        Project     proj;
        std::string path   = rpv_path.string();
        const Project::OpenResult result = proj.Open(path);
        const std::string message = ProjectTestPeer{proj}.OpenErrorMessage();

        std::error_code ec;
        fs::remove(rpv_path, ec);

        // Close the queued error dialog so it doesn't block later tests.
        ctx->Yield(2);
        ctx->PopupCloseAll();
        ctx->Yield(2);

        IM_CHECK(result == Project::OpenResult::Failed);
        IM_CHECK(message.find("invalid or corrupted") != std::string::npos);
    };

    // AIPROFVIS-651: an event or sample spanning a chunk boundary comes back in both
    // chunks, and only one copy may be kept. The sample trace fits in one 30 s chunk,
    // so each track is refetched in many small chunks to put boundaries inside it.
    t = IM_REGISTER_TEST(e, "app", "sys_track_chunk_boundary_dedup");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        DataProvider* dp = tv->GetDataProvider();
        IM_CHECK(dp != nullptr);
        if (dp == nullptr) return;
        const TimelineModel& tlm = dp->DataModel().GetTimeline();

        constexpr double kChunks = 64.0;
        constexpr float  kWidth  = 100000.0f;

        size_t event_tracks  = 0;
        size_t sample_tracks = 0;
        size_t duplicates    = 0;
        for (TrackItem* track : TimelineViewTestPeer{*tlv}.DisplayedTracks())
        {
            const RawTrackData* before = tlm.GetTrackData(track->GetID());
            if (before == nullptr || !track->AllDataReady() || track->HasPendingRequests())
                continue;
            const double   start_ts    = before->GetStartTs();
            const double   end_ts      = before->GetEndTs();
            const uint64_t prior_group = before->GetDataGroupID();
            if (end_ts <= start_ts) continue;

            TrackItemTestPeer peer{*track};
            const uint64_t    orig_chunk = peer.ChunkDuration();
            peer.SetChunkDuration(
                std::max<uint64_t>(1, static_cast<uint64_t>((end_ts - start_ts) / kChunks)));
            track->RequestData(start_ts, end_ts, kWidth);

            const RawTrackData* after = nullptr;
            for (int i = 0; i < 600; i++)
            {
                ctx->Yield();
                after = tlm.GetTrackData(track->GetID());
                if (after && after->GetDataGroupID() != prior_group &&
                    !track->HasPendingRequests() && track->AllDataReady())
                    break;
                after = nullptr;
            }
            peer.SetChunkDuration(orig_chunk);
            IM_CHECK(after != nullptr);
            if (after == nullptr) break;

            if (const RawTrackEventData* events = dynamic_cast<const RawTrackEventData*>(after))
            {
                std::unordered_set<uint64_t> ids;
                for (const TraceEvent& event : events->GetData())
                    if (!ids.insert(event.m_id.uuid).second) duplicates++;
                if (!events->GetData().empty()) event_tracks++;
            }
            else if (const RawTrackSampleData* samples =
                         dynamic_cast<const RawTrackSampleData*>(after))
            {
                std::unordered_set<double> timestamps;
                for (const TraceCounter& sample : samples->GetData())
                    if (!timestamps.insert(sample.m_start_ts).second) duplicates++;
                if (!samples->GetData().empty()) sample_tracks++;
            }

            // Drop the small-chunk data so the timeline refetches it normally.
            track->ReleaseData();
        }
        ctx->Yield(5);

        ctx->LogInfo("Checked %zu event and %zu sample tracks, %zu duplicates",
                     event_tracks, sample_tracks, duplicates);
        IM_CHECK(event_tracks > 0);
        IM_CHECK(duplicates == 0);
    };

    // AIPROFVIS-81: Event Details dropped the argument list for HIP API events.
    // Presence/shape only -- the args come back asynchronously through the
    // controller, with no single table to build a value oracle from.
    t = IM_REGISTER_TEST(e, "app", "sys_event_details_shows_hip_args");
    t->TestFunc = [](ImGuiTestContext* ctx)
    {
        TraceView* tv = GetTraceViewOrSkip(ctx);
        if (!tv) return;
        AnalysisView* av = TraceViewTestPeer{*tv}.AnalysisViewPtr();
        IM_CHECK(av != nullptr);
        if (av == nullptr) return;
        EventsView* ev = AnalysisViewTestPeer{*av}.EventsViewPtr();
        IM_CHECK(ev != nullptr);
        if (ev == nullptr) return;
        TimelineView* tlv = TraceViewTestPeer{*tv}.TimelineViewPtr();
        IM_CHECK(tlv != nullptr);
        if (tlv == nullptr) return;
        std::shared_ptr<TimelineSelection> sel = tv->GetTimelineSelection();
        IM_CHECK(sel != nullptr);
        if (sel == nullptr) return;

        // A stray modal swallows hover for the windows beneath it, which would make
        // the canvas click a no-op. Close any open popup before clicking the timeline.
        ctx->PopupCloseAll();
        ctx->Yield(2);

        // A prior test may have left an event selected. The clear is dispatched
        // through EventManager, so yield before asserting the empty baseline.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(3);
        IM_CHECK(EventsViewTestPeer{*ev}.EventItemCount() == 0);

        // Only HIP API events carry the call's argument list, so restrict the
        // search to Launch-type tracks. Chart items populate after the track's
        // data fetch drains, so poll for one that has events.
        FlameTrackItem* flame = nullptr;
        for (int i = 0; i < 60 && flame == nullptr; i++)
        {
            for (FlameTrackItem* candidate :
                 TimelineViewTestPeer{*tlv}.DisplayedFlameTracks())
            {
                const TrackInfo* info = candidate->GetTrackInfo();
                if (info == nullptr ||
                    info->operation_types.count(kRocProfVisDmOperationLaunch) == 0)
                    continue;
                if (FlameTrackItemTestPeer{*candidate}.ChartItemCount() > 0)
                {
                    flame = candidate;
                    break;
                }
            }
            if (flame == nullptr) ctx->Yield(2);
        }
        if (flame == nullptr)
        {
            ctx->LogWarning("SKIP: no HIP-API event with args to inspect in this trace");
            return;
        }

        // Gather bars from the HIP track's own FV window, not the first track's, so
        // the clicked bar belongs to the Launch-type track asserted on above. The
        // window id is 0 until that track has rendered, so poll for it.
        ImVec2 event_center(0.0f, 0.0f);
        bool   have_center = false;
        for (int i = 0; i < 60 && !have_center; i++)
        {
            ctx->Yield(2);
            have_center = FirstEventScreenCenter(
                ctx, FlameTrackItemTestPeer{*flame}.FlameWindowId(), event_center);
        }
        IM_CHECK(have_center);
        if (!have_center) return;

        // Selection is deferred a frame, so move/release with the mouse parked.
        ctx->MouseMoveToPos(event_center);
        ctx->Yield(2);
        ctx->MouseDown(0);
        ctx->Yield(1);
        ctx->MouseUp(0);
        ctx->Yield(3);

        // The click lands on the widest bar, so there is no pre-chosen event. Assert
        // the selected event carries named args, not that a specific event was
        // selected. The event details, and with them the args, arrive
        // asynchronously. New items are emplace_front'ed, but scan every cached item
        // rather than relying on that ordering.
        size_t arg_item  = 0;
        size_t arg_count = 0;
        for (int i = 0; i < 60 && arg_count == 0; i++)
        {
            ctx->Yield(2);
            EventsViewTestPeer peer{*ev};
            for (size_t idx = 0; idx < peer.EventItemCount(); idx++)
            {
                if (peer.ArgCount(idx) > 0)
                {
                    arg_item  = idx;
                    arg_count = peer.ArgCount(idx);
                    break;
                }
            }
        }
        bool have_named_arg = false;
        for (size_t a = 0; a < arg_count; a++)
        {
            if (!EventsViewTestPeer{*ev}.ArgName(arg_item, a).empty())
            {
                have_named_arg = true;
                break;
            }
        }

        // Restore before asserting: IM_CHECK early-returns on failure, which
        // would otherwise leak a selected event into later tests.
        TraceViewTestPeer{*tv}.ClearEventSelection();
        ctx->Yield(2);

        IM_CHECK(arg_count > 0);
        IM_CHECK(have_named_arg);
    };

#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
    // Each open trace keeps its own Ask Optiq conversation, a link lets one
    // trace's read tools reach the other, and closing a trace takes its
    // conversation with it. Drives the tools directly, so no endpoint is needed.
    t           = IM_REGISTER_TEST(e, "app", "sys_assistant_linked_traces");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        namespace fs   = std::filesystem;
        AppWindow* app = AppWindow::GetInstance();
        IM_CHECK(app != nullptr);
        if(app == nullptr)
        {
            return;
        }
        TabContainer* tc = AppWindowTestPeer{ *app }.TabContainerPtr();
        IM_CHECK(tc != nullptr);
        if(tc == nullptr)
        {
            return;
        }
        TabStateGuard tab_guard(ctx, tc);

        const fs::path sample("sample/rocpd-transpose.db");
        if(!fs::exists(sample))
        {
            ctx->LogWarning("SKIP: sample/rocpd-transpose.db not found");
            return;
        }

        // A second system trace at its own path: the sample copied with its
        // write-ahead log, so the copy holds the same capture.
        std::error_code ec;
        const fs::path  dir = fs::temp_directory_path() / "rocprofvis_assistant_links";
        fs::create_directories(dir, ec);
        const fs::path copy = dir / "run2" / sample.filename();
        fs::create_directories(copy.parent_path(), ec);
        if(!CopyFileShared(sample, copy))
        {
            ctx->LogWarning("SKIP: could not copy the sample db");
            return;
        }
        fs::path sample_wal = sample;
        sample_wal += "-wal";
        fs::path copy_wal = copy;
        copy_wal += "-wal";
        fs::remove(copy_wal, ec);
        if(fs::exists(sample_wal))
        {
            CopyFileShared(sample_wal, copy_wal);
        }

        const std::string id_a = fs::weakly_canonical(sample).string();
        const std::string id_b = fs::weakly_canonical(copy).string();
        if(app->GetProject(id_a) == nullptr)
        {
            ctx->LogWarning("SKIP: start the UI tests with rocpd-transpose.db");
            return;
        }

        ScratchTraceLinks      scratch_links((dir / "trace_links.json").string());
        AssistantPanelOpen     panel_open;
        AssistantPanelTestPeer peer{ *AssistantPanel::GetInstance() };

        app->OpenFile(id_b);
        for(int i = 0;
            i < 3000 && !(AssistantTraceReady(id_a) && AssistantTraceReady(id_b)); i++)
        {
            ctx->Yield();
        }
        IM_CHECK(AssistantTraceReady(id_a));
        IM_CHECK(AssistantTraceReady(id_b));

        // The conversation on screen follows the tab, and each keeps its own lines.
        tc->SetActiveTab(id_b);
        ctx->Yield(3);
        IM_CHECK(peer.ViewProjectId() == id_b);
        peer.AddUserLine(id_a, "about run 1");
        IM_CHECK(peer.LineCount(id_a) == 1);
        IM_CHECK(peer.LineCount(id_b) == 0);
        tc->SetActiveTab(id_a);
        ctx->Yield(3);
        IM_CHECK(peer.ViewProjectId() == id_a);
        IM_CHECK(peer.LineCount(id_a) == 1);
        peer.DropConversation(id_a);

        // Duplicate visible names are ambiguous, but the listed tab ref picks
        // one without exposing its full path to the model.
        AssistantToolStartResult result =
            StartAssistantTool(MakeAssistantToolContext(id_a), "switch_tab",
                               "{\"name\":\"rocpd-transpose.db\"}");
        IM_CHECK(result.content.find("Nothing matches") != std::string::npos);
        result = StartAssistantTool(MakeAssistantToolContext(id_a), "switch_tab", "{}");
        const size_t first_ref      = result.content.find("ref=");
        const size_t second_ref     = first_ref == std::string::npos
                                          ? std::string::npos
                                          : result.content.find("ref=", first_ref + 4);
        const size_t second_ref_end = second_ref == std::string::npos
                                          ? std::string::npos
                                          : result.content.find(' ', second_ref + 4);
        IM_CHECK(second_ref != std::string::npos);
        IM_CHECK(second_ref_end != std::string::npos);
        if(second_ref == std::string::npos || second_ref_end == std::string::npos)
        {
            return;
        }
        const std::string target_ref =
            result.content.substr(second_ref + 4, second_ref_end - second_ref - 4);
        result = StartAssistantTool(MakeAssistantToolContext(id_a), "switch_tab",
                                    "{\"name\":\"" + target_ref + "\"}");
        IM_CHECK(result.stop_tool_queue);
        ctx->Yield(3);
        IM_CHECK(app->GetCurrentProject() != nullptr);
        IM_CHECK(app->GetCurrentProject()->GetID() == id_b);

        // Extra JSON fields are accepted by the endpoint parser. A stale trace
        // link must not redirect a compute handler into a system data model.
        AssistantToolContext compute_context;
        compute_context.is_compute = true;
#    ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
        result = StartAssistantTool(compute_context, "compute_overview",
                                    "{\"trace\":\"stale-link\"}");
        IM_CHECK(result.content.find(
                     "Linked-trace reads are available only for system traces") !=
                 std::string::npos);
#    else
        result = StartAssistantTool(compute_context, "compute_overview", "{}");
        IM_CHECK(result.content.find(
                     "this build of Ask Optiq reads system traces only") !=
                 std::string::npos);
#    endif

        // Link the sample as the baseline of its copy.
        TraceLinkMember baseline;
        baseline.path  = id_a;
        baseline.label = "run1";
        TraceLinkMember target;
        target.path  = id_b;
        target.label = "run2";
        IM_CHECK(AssistantTraceLinks().Link(baseline, target) ==
                 TraceLinkResult::kLinked);
        const std::vector<TraceLink> links = AssistantTraceLinks().LinksOf(id_b);
        IM_CHECK(links.size() == 1);
        if(links.size() != 1)
        {
            return;
        }
        const std::string ref = links[0].group_id;
        IM_CHECK(
            BuildAssistantLinkBlock(MakeAssistantToolContext(id_b)).find("ref=" + ref) !=
            std::string::npos);

        // The copy reads the sample's tracks through the link, labelled as such.
        result = StartAssistantTool(MakeAssistantToolContext(id_b), "list_tracks",
                                    "{\"trace\":\"" + ref + "\"}");
        IM_CHECK(!result.pending);
        IM_CHECK(result.fetch.project_id == id_a);
        IM_CHECK(result.content.find("[read from linked trace " + ref) !=
                 std::string::npos);
        IM_CHECK(result.content.find("track_id=") != std::string::npos);

        // UI tools stay on their own trace, and an unknown ref names what is linked.
        result =
            StartAssistantTool(MakeAssistantToolContext(id_b), "goto",
                               "{\"trace\":\"" + ref + "\",\"start_ns\":0,\"end_ns\":1}");
        IM_CHECK(result.content.find("only applies to the tools that read data") !=
                 std::string::npos);
        result = StartAssistantTool(MakeAssistantToolContext(id_b), "list_tracks",
                                    "{\"trace\":\"link-none\"}");
        IM_CHECK(result.content.find("No linked trace matches") != std::string::npos);

        // Two copies of one capture compare as unchanged once both summaries load.
        result =
            StartAssistantTool(MakeAssistantToolContext(id_b), "compare_traces", "{}");
        for(int i = 0; i < 3000 && result.pending; i++)
        {
            ctx->Yield();
            result = StartAssistantTool(MakeAssistantToolContext(id_b), "compare_traces",
                                        "{}");
        }
        IM_CHECK(!result.pending);
        IM_CHECK(result.content.find("baseline: ") != std::string::npos);
        IM_CHECK(result.content.find("span_ns: ") != std::string::npos);
        IM_CHECK(result.content.find("(0, 0.0%)") != std::string::npos);
        IM_CHECK(result.content.find("new in target") == std::string::npos);
        IM_CHECK(result.content.find("gone from target") == std::string::npos);

        // Closing the copy drops its conversation; the link stays and reports
        // the trace as closed.
        IM_CHECK(peer.HasConversation(id_b));
        tc->RemoveTab(id_b);
        ctx->Yield(3);
        IM_CHECK(!peer.HasConversation(id_b));
        result = StartAssistantTool(MakeAssistantToolContext(id_a), "list_tracks",
                                    "{\"trace\":\"" + ref + "\"}");
        IM_CHECK(result.content.find("not open") != std::string::npos);
    };

    // A scroll target belongs to one conversation and lasts until its transcript
    // has been drawn: the one on screen is spent within a few frames, and one
    // for a trace that is not in front keeps waiting. Checked on the panel's
    // state, so it needs no endpoint and no particular trace.
    t           = IM_REGISTER_TEST(e, "app", "common_assistant_scroll_target");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        // More frames than the panel spends on one target.
        constexpr int SETTLE_FRAMES = 10;

        AssistantPanelOpen     panel_open;
        AssistantPanelTestPeer peer{ *AssistantPanel::GetInstance() };
        ctx->Yield(3);
        const std::string on_screen  = peer.ViewProjectId();
        const std::string off_screen = on_screen + "#not-open";

        peer.AddAnswer(off_screen, "An answer nobody is looking at.");
        peer.AddAnswer(on_screen, "An answer on screen.");
        const bool armed =
            peer.ScrollPending(on_screen) && peer.ScrollPending(off_screen);
        ctx->Yield(SETTLE_FRAMES);
        const bool spent = !peer.ScrollPending(on_screen);
        const bool kept  = peer.ScrollPending(off_screen);

        // Dropped before the checks, so a failure leaves no lines behind for
        // whichever test runs next.
        peer.DropConversation(on_screen);
        peer.DropConversation(off_screen);

        IM_CHECK(armed);
        IM_CHECK(spent);
        IM_CHECK(kept);
    };

    // Tool activity must not pull the reader back after they take over the
    // scrollbar. The answer and the next turn can still set new targets.
    t           = IM_REGISTER_TEST(e, "app", "common_assistant_scroll_pause");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        AssistantPanelOpen     panel_open;
        AssistantPanelTestPeer peer{ *AssistantPanel::GetInstance() };
        ctx->Yield(3);
        const std::string project_id = peer.ViewProjectId();
        const std::string previous   = peer.BeginScrollTestTurn(project_id);

        peer.FollowToolActivity();
        const bool armed = peer.ScrollPending(project_id);
        peer.CancelViewedScroll();
        const bool cancelled = !peer.ScrollPending(project_id);
        peer.FollowToolActivity();
        const bool stayed_paused = !peer.ScrollPending(project_id);

        peer.EndScrollTestTurn(previous);
        peer.AddAnswer(project_id, "The answer still has its own scroll target.");
        const bool answer_armed = peer.FollowingAnswer(project_id);

        const std::string next_previous = peer.BeginScrollTestTurn(project_id);
        peer.FollowToolActivity();
        const bool next_turn_followed =
            peer.ScrollPending(project_id) && !peer.FollowingAnswer(project_id);
        peer.EndScrollTestTurn(next_previous);
        peer.DropConversation(project_id);

        IM_CHECK(armed);
        IM_CHECK(cancelled);
        IM_CHECK(stayed_paused);
        IM_CHECK(answer_armed);
        IM_CHECK(next_turn_followed);
    };

    // The model name in the Ask Optiq header opens the model editor. The pill
    // that stands in for it before an endpoint is set opens Preferences.
    t           = IM_REGISTER_TEST(e, "app", "common_assistant_header_model_editor");
    t->TestFunc = [](ImGuiTestContext* ctx) {
        AssistantPanelOpen       panel_open;
        AssistantSettingsRestore settings_restore;
        ctx->Yield(3);
        ctx->SetRef("Main Window");

        // A placeholder URL draws the context pill. Cancel does not save, and
        // AssistantSettingsRestore puts the previous endpoint back.
        AssistantSettings& assistant =
            SettingsManager::GetInstance().GetUserSettings().assistant;
        if(assistant.active >= assistant.providers.size())
        {
            assistant.providers.push_back(MakeDefaultAssistantProvider());
            assistant.active = assistant.providers.size() - 1;
        }
        const std::string endpoint = "http://127.0.0.1:1";
        assistant.providers[assistant.active].endpoint_url = endpoint;
        ctx->Yield(3);

        // The right end shows the context size, or token counts once the
        // endpoint has reported them. Neither is a link.
        ctx->MouseMove("**/##assistant_context_chip", ImGuiTestOpFlags_MoveToEdgeR);
        ctx->MouseClick();
        ctx->Yield(3);
        IM_CHECK(!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));

        // The name opens the model editor, with its name field focused. Closing
        // it without typing leaves the model as it was.
        const std::string model_before = assistant.providers[assistant.active].model;
        ctx->MouseMove("**/##assistant_context_chip", ImGuiTestOpFlags_MoveToEdgeL);
        ctx->MouseClick();
        ctx->Yield(3);
        IM_CHECK(ctx->ItemExists("//$FOCUSED/##assistant_model_name"));
        IM_CHECK(!CancelAssistantSettings(ctx));
        ctx->PopupCloseAll();
        ctx->Yield(2);
        IM_CHECK(!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
        IM_CHECK(assistant.providers[assistant.active].model == model_before);

        // The header can also be activated without a mouse. The settings link
        // still opens Preferences, where URL edits remain drafts until OK.
        ctx->ItemNavActivate("**/##assistant_context_chip");
        ctx->Yield(3);
        IM_CHECK(ctx->ItemExists("//$FOCUSED/##assistant_model_name"));
        ctx->ItemClick("//$FOCUSED/Edit URL and key...");
        ctx->Yield(3);
        ctx->SetRef("//Settings");
        IM_CHECK(!ctx->ItemExists("**/Test connection"));
        ctx->ItemInputValue("**/##assistant_url", "not an endpoint");
        IM_CHECK(assistant.providers[assistant.active].endpoint_url == endpoint);
        IM_CHECK(CancelAssistantSettings(ctx));
        IM_CHECK(assistant.providers[assistant.active].model == model_before);

        // With no endpoint, a pill in the same place leads to the settings page.
        for(AssistantProvider& provider : assistant.providers)
        {
            provider.endpoint_url.clear();
        }
        ctx->Yield(3);
        IM_CHECK(!ctx->ItemExists("**/##assistant_context_chip"));
        IM_CHECK(ctx->ItemExists("**/##assistant_setup_chip"));
        ctx->ItemClick("**/##assistant_setup_chip");
        ctx->Yield(3);
        IM_CHECK(CancelAssistantSettings(ctx));
    };
#endif
}
