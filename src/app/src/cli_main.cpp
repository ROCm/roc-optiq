// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// roc-optiq-cli: Ask Optiq from a terminal. The whole view runs headless on
// Dear ImGui's null backend - no window and no GPU - so a question goes through
// the same Ask Optiq panel, tools, settings, and endpoint as in the app.
// stdout carries results only; progress and warnings go to stderr.

#include "imgui.h"
#include "imgui_impl_null.h"
#include "rocprofvis_cli_parser.h"
#include "rocprofvis_view_cli.h"
#include "rocprofvis_view_module.h"
#include "spdlog/sinks/basic_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#include "spdlog/spdlog.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#    define NOMINMAX
#    include <windows.h>
#endif

namespace
{

constexpr int         EXIT_USAGE               = 2;
constexpr const char* LOG_FILE_NAME            = "roc-optiq-cli.log";
constexpr const char* LOGGER_NAME              = "roc-optiq-cli";
constexpr int         FRAME_SLEEP_MILLISECONDS = 2;
constexpr int         DECIMAL_BASE             = 10;
// Any id other than ImTextureID_Invalid: nothing is ever drawn with it.
constexpr ImTextureID PLACEHOLDER_TEXTURE = static_cast<ImTextureID>(1);

// The CLI keeps its own log beside the app's, at debug level like the app, so
// a run can be read back - every tool call and reply is logged at debug. Only
// errors reach the terminal: the view warns about routine things, such as the
// timeline fetches it cancels on exit, and Ask Optiq's own problems are
// printed as notices.
void
enable_cli_log()
{
    const std::filesystem::path log_path =
        std::filesystem::path(rocprofvis_get_application_log_path()) / LOG_FILE_NAME;
    std::vector<spdlog::sink_ptr> sinks;
    sinks.push_back(
        std::make_shared<spdlog::sinks::basic_file_sink_mt>(log_path.string(), true));
    sinks.back()->set_level(spdlog::level::debug);
    sinks.push_back(std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
    sinks.back()->set_level(spdlog::level::err);
    std::shared_ptr<spdlog::logger> logger =
        std::make_shared<spdlog::logger>(LOGGER_NAME, sinks.begin(), sinks.end());
    logger->set_level(spdlog::level::debug);
    spdlog::set_default_logger(logger);
}

// Images load as usual but have nowhere to draw. A texture they can hold keeps
// them from failing, and warning, on every frame.
ImTextureID
create_placeholder_texture(void*, const unsigned char*, int, int)
{
    return PLACEHOLDER_TEXTURE;
}

void
destroy_placeholder_texture(void*, ImTextureID)
{}

void
add_options(RocProfVis::App::CLIParser& cli_parser)
{
    cli_parser.SetAppDescription(
        "roc-optiq-cli",
        "Ask Optiq from the command line. Uses the endpoint, model and key saved in "
        "the app's Preferences.");
    cli_parser.AddOption("f", "file", "Trace to open (.db, .rpd, or .rpv). Required.",
                         true);
    cli_parser.AddOption("a", "ask", "Ask one question and print the answer", true);
    cli_parser.AddOption("x", "explain", "Ask Explain this view and print the answer",
                         false);
    cli_parser.AddOption("t", "tool", "Run one Ask Optiq tool and print what it returns",
                         true);
    cli_parser.AddOption("j", "args", "Arguments for --tool, as one JSON object", true);
    cli_parser.AddOption("e", "eval",
                         "Ask every question of an answer key and grade the answers. "
                         "Exits 0 when every check passes, 1 when one fails",
                         true);
    cli_parser.AddOption("p", "passes", "How many times --eval asks every question",
                         true);
    cli_parser.AddOption("r", "report", "Write the --eval report to this Markdown file",
                         true);
    cli_parser.AddOption("g", "fingerprint",
                         "Print the fingerprint an answer key records for the trace",
                         false);
    cli_parser.AddOption("m", "model", "Ask this model instead of the saved one", true);
    cli_parser.AddOption("h", "help", "Show this help and exit", false);
}

bool
read_options(const RocProfVis::App::CLIParser& cli_parser,
             rocprofvis_view_cli_options_t& options, std::string& error_out)
{
    options.trace_path      = cli_parser.GetOptionValue("file");
    options.question        = cli_parser.GetOptionValue("ask");
    options.explain         = cli_parser.WasOptionFound("explain");
    options.tool            = cli_parser.GetOptionValue("tool");
    options.tool_arguments  = cli_parser.GetOptionValue("args");
    options.answer_key_path = cli_parser.GetOptionValue("eval");
    options.report_path     = cli_parser.GetOptionValue("report");
    options.fingerprint     = cli_parser.WasOptionFound("fingerprint");
    options.model           = cli_parser.GetOptionValue("model");
    if(cli_parser.WasOptionFound("passes"))
    {
        const std::string   text   = cli_parser.GetOptionValue("passes");
        char*               end    = nullptr;
        const unsigned long passes = std::strtoul(text.c_str(), &end, DECIMAL_BASE);
        if(text.empty() || end == nullptr || *end != '\0' || passes == 0)
        {
            error_out = "--passes takes a whole number of passes, such as 3.";
            return false;
        }
        options.passes = static_cast<uint32_t>(passes);
    }
    return true;
}

void
flush_job_output()
{
    const std::string output = rocprofvis_view_cli_take_output();
    if(!output.empty())
    {
        std::cout << output << std::flush;
    }
    const std::string messages = rocprofvis_view_cli_take_messages();
    if(!messages.empty())
    {
        std::cerr << messages << std::flush;
    }
}

// One frame of the view, drawn into nothing.
void
render_headless_frame()
{
    ImGui_ImplNull_NewFrame();
    ImGui::NewFrame();
    rocprofvis_view_render(kRocProfVisViewRenderOption_None);
    ImGui::Render();
    ImGui_ImplNullRender_RenderDrawData(ImGui::GetDrawData());
}

}  // namespace

int
main(int argc, char** argv)
{
#ifdef _WIN32
    // Answers quote units such as microseconds, which are not ASCII.
    SetConsoleOutputCP(CP_UTF8);
#endif
    enable_cli_log();

    RocProfVis::App::CLIParser cli_parser;
    add_options(cli_parser);
    cli_parser.Parse(argc, argv);
    if(cli_parser.WasOptionFound("help") || argc <= 1)
    {
        std::cout << cli_parser.GetHelp() << std::flush;
        return 0;
    }
    rocprofvis_view_cli_options_t options;
    std::string                   error;
    if(!read_options(cli_parser, options, error))
    {
        std::cerr << error << std::endl;
        return EXIT_USAGE;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui_ImplNull_Init();
    ImGui::StyleColorsLight();

    int exit_code = EXIT_USAGE;
    if(rocprofvis_view_init([](int) {}, kRocProfVisViewFileDialog_ImGui))
    {
        // A headless run has no layout of its own to keep, and must not save one
        // over the app's.
        ImGui::GetIO().IniFilename = nullptr;
        rocprofvis_view_set_texture_backend(create_placeholder_texture,
                                            destroy_placeholder_texture, nullptr);
        bool running = rocprofvis_view_cli_start(options);
        while(running)
        {
            render_headless_frame();
            running = rocprofvis_view_cli_update();
            flush_job_output();
            if(running)
            {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(FRAME_SLEEP_MILLISECONDS));
            }
        }
        flush_job_output();
        exit_code = rocprofvis_view_cli_exit_code();
        rocprofvis_view_destroy();
        rocprofvis_view_set_texture_backend(nullptr, nullptr, nullptr);
    }
    else
    {
        std::cerr << "Optiq could not start." << std::endl;
    }

    ImGui_ImplNull_Shutdown();
    ImGui::DestroyContext();
    return exit_code;
}
