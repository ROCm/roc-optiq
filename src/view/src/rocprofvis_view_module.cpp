// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_view_module.h"
#include "rocprofvis_appwindow.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_utils.h"
#include "widgets/rocprofvis_image_helpers.h"
#include "spdlog/spdlog.h"

using namespace RocProfVis::View;

bool
rocprofvis_view_init(std::function<void(int)>                 notification_callback,
                     rocprofvis_view_file_dialog_preference_t file_dialog_pref)
{
    auto app = AppWindow::GetInstance();
    app->SetFileDialogPreference(file_dialog_pref);
    bool result = app->Init();
    if(!result)
    {
        spdlog::error("Failed initializing the Application Window");
    }
    else 
    {
        app->SetNotificationCallback(notification_callback);
    }
    return result;

}

void
rocprofvis_view_render(const rocprofvis_view_render_options_t& render_options)
{
    if(static_cast<int>(render_options) &
       static_cast<int>(rocprofvis_view_render_options_t::kRocProfVisViewRenderOption_RequestExit))
    {
        AppWindow::GetInstance()->ShowCloseConfirm();
    }
    AppWindow::GetInstance()->Render();
}

void
rocprofvis_view_destroy()
{
    AppWindow::GetInstance()->DestroyInstance();
}

void
rocprofvis_view_open_files(const std::vector<std::string>& file_paths)
{
    // Opening several files at once auto-groups them into a new project.
    AppWindow::GetInstance()->OpenFiles(file_paths);
}

void
rocprofvis_view_restore_session()
{
    AppWindow::GetInstance()->RestoreSession();
}

void
rocprofvis_view_set_fullscreen_state(bool is_fullscreen)
{
    AppWindow::GetInstance()->SetFullscreenState(is_fullscreen);
}

void
rocprofvis_view_set_texture_backend(
    rocprofvis_view_create_texture_rgba32_t create_texture,
    rocprofvis_view_destroy_texture_t       destroy_texture,
    void*                                  user_data)
{
    GuiTexture::SetBackend(create_texture, destroy_texture, user_data);
}

std::string
rocprofvis_get_application_config_path()
{
    // Get the application config path
    return get_application_config_path(true);
}

std::string
rocprofvis_get_application_log_path()
{
    return get_application_log_path(true);
}

bool
rocprofvis_view_is_remote_display_session()
{
    return is_remote_display_session();
}

bool
rocprofvis_view_wants_continuous_render()
{
    return AppWindow::GetInstance()->WantsContinuousRender();
}

bool
rocprofvis_view_get_drag_repair_enabled()
{
    return SettingsManager::GetInstance().GetUserSettings().linux_drag_repair;
}

void
rocprofvis_view_set_drag_repair_enabled(bool enabled)
{
    SettingsManager& settings = SettingsManager::GetInstance();
    UserSettings     previous = settings.GetUserSettings();
    if(previous.linux_drag_repair == enabled)
    {
        return;
    }

    settings.GetUserSettings().linux_drag_repair = enabled;
    settings.ApplyUserSettings(previous, true);
}

void
rocprofvis_view_set_enable_profiler_hub(bool enabled)
{
    SettingsManager& settings = SettingsManager::GetInstance();
    UserSettings     previous = settings.GetUserSettings();

    if(previous.enable_profiler_hub != enabled)
    {
        spdlog::info("Profiler Hub setting changed from {} to {}", previous.enable_profiler_hub, enabled);
        settings.GetUserSettings().enable_profiler_hub = enabled;
        settings.ApplyUserSettings(previous, true);
    }
}
