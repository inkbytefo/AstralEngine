#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace astral::editor::detail {

void EditorConsoleSink::write(core::LogLevel level, std::string_view category,
                              std::string_view message) {
    std::scoped_lock lock(mutex_);
    if (entries_.size() >= kMaxEntries) {
        entries_.erase(entries_.begin());
    }
    entries_.push_back(ConsoleEntry{level, std::string(category), std::string(message),
                                    frame_index_.load(std::memory_order_relaxed)});
}

void EditorConsoleSink::clear() noexcept {
    std::scoped_lock lock(mutex_);
    entries_.clear();
}

void EditorConsoleSink::copy_to(std::vector<ConsoleEntry>& out) const {
    std::scoped_lock lock(mutex_);
    out = entries_;
}

void scan_asset_directory(const assets::Vfs& vfs, const std::string& project_root,
                          std::vector<AssetBrowserEntry>& out_entries) {
    out_entries.clear();
    const std::vector<std::string> vfs_files = vfs.list_files();
    if (!vfs_files.empty()) {
        out_entries.reserve(vfs_files.size());
        for (const std::string& vp : vfs_files) {
            const std::filesystem::path p(vp);
            out_entries.push_back(
                AssetBrowserEntry{vp, p.filename().string(), p.extension().string(), false, 0U});
        }
        std::sort(out_entries.begin(), out_entries.end(),
                  [](const AssetBrowserEntry& a, const AssetBrowserEntry& b) {
                      return a.virtual_path < b.virtual_path;
                  });
        return;
    }

    if (project_root.empty()) {
        return;
    }
    std::error_code ec;
    const std::filesystem::path root(project_root);
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return;
    }
    size_t scanned = 0U;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec || scanned >= 512U) {
            break;
        }
        const std::filesystem::path rel = std::filesystem::relative(entry.path(), root, ec);
        if (ec) {
            continue;
        }
        const bool is_dir = entry.is_directory(ec);
        const uint64_t sz = is_dir ? 0U : entry.file_size(ec);
        out_entries.push_back(AssetBrowserEntry{rel.generic_string(),
                                                entry.path().filename().string(),
                                                entry.path().extension().string(), is_dir, sz});
        ++scanned;
    }
    std::sort(out_entries.begin(), out_entries.end(),
              [](const AssetBrowserEntry& a, const AssetBrowserEntry& b) {
                  return a.virtual_path < b.virtual_path;
              });
}

void draw_asset_browser_panel(std::span<const AssetBrowserEntry> entries, bool& want_refresh,
                              EditorPanelFlags& panels, UiInteractionState& ui) {
    if (!panels.asset_browser) {
        return;
    }
    if (ImGui::Begin("Asset Browser", &panels.asset_browser)) {
        if (ImGui::SmallButton("Refresh")) {
            want_refresh = true;
        }
        ImGui::SameLine();
        char filter_buf[128]{};
        const size_t n = std::min(ui.asset_filter.size(), sizeof(filter_buf) - 1U);
        std::memcpy(filter_buf, ui.asset_filter.data(), n);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::InputText("Filter", filter_buf, sizeof(filter_buf))) {
            ui.asset_filter = filter_buf;
        }
        ImGui::Separator();

        if (entries.empty()) {
            ImGui::TextDisabled("No project assets discovered.");
        } else if (ImGui::BeginTable("##AssetTable", 3,
                                     ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                         ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 72.0f);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 72.0f);
            ImGui::TableHeadersRow();
            for (const auto& e : entries) {
                if (!ui.asset_filter.empty() &&
                    e.virtual_path.find(ui.asset_filter) == std::string::npos) {
                    continue;
                }
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(e.virtual_path.c_str(), false,
                                      ImGuiSelectableFlags_SpanAllColumns)) {
                    if (!e.is_directory && e.extension == ".json") {
                        ui.pending_open_scene = e.virtual_path;
                    }
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(
                    e.is_directory ? "DIR" : (e.extension.empty() ? "FILE" : e.extension.c_str()));
                ImGui::TableNextColumn();
                ImGui::Text("%llu B", static_cast<unsigned long long>(e.size_bytes));
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void draw_render_graph_panel(const RenderGraphSnapshot& rg, EditorPanelFlags& panels) {
    if (!panels.render_graph) {
        return;
    }
    if (ImGui::Begin("RenderGraph", &panels.render_graph)) {
        ImGui::Text("Passes: %u executed / %u total (%u culled) | Barriers: %u", rg.executed_passes,
                    rg.total_passes, rg.culled_passes, rg.barrier_count);
        ImGui::Text("Transients: %u alloc, %u reused", rg.transient_textures_allocated,
                    rg.transient_textures_reused);
        const float frac = rg.arena_capacity_bytes > 0U
                               ? static_cast<float>(rg.arena_used_bytes) /
                                     static_cast<float>(rg.arena_capacity_bytes)
                               : 0.0f;
        char arena_lbl[64]{};
        std::snprintf(arena_lbl, sizeof(arena_lbl), "Arena: %.1f / %.0f KiB",
                      static_cast<double>(rg.arena_used_bytes) / 1024.0,
                      static_cast<double>(rg.arena_capacity_bytes) / 1024.0);
        ImGui::ProgressBar(std::clamp(frac, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f), arena_lbl);
        ImGui::Separator();

        if (ImGui::BeginTable("##RGPasses", 3,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("GPU (ms)", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 68.0f);
            ImGui::TableHeadersRow();
            for (const auto& p : rg.passes) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%.3f", p.gpu_ms);
                ImGui::TableNextColumn();
                if (p.culled) {
                    ImGui::TextDisabled("Culled");
                } else {
                    ImGui::TextColored(ImVec4(0.35f, 0.88f, 0.45f, 1.0f), "Active");
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void draw_console_panel(std::span<const ConsoleEntry> entries, bool& want_clear,
                        EditorPanelFlags& panels, UiInteractionState& ui) {
    if (!panels.console) {
        return;
    }
    if (ImGui::Begin("Console", &panels.console)) {
        if (ImGui::SmallButton("Clear")) {
            want_clear = true;
        }
        ImGui::SameLine();
        static constexpr const char* kLevels[] = {"Trace", "Debug", "Info", "Warn", "Error"};
        int lvl = std::clamp(static_cast<int>(ui.console_min_level), 0, 4);
        ImGui::SetNextItemWidth(100.0f);
        if (ImGui::Combo("Min Level", &lvl, kLevels, 5)) {
            ui.console_min_level = static_cast<core::LogLevel>(lvl);
        }
        ImGui::Separator();

        if (ImGui::BeginChild("##ConsoleScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None)) {
            for (const auto& e : entries) {
                if (static_cast<uint8_t>(e.level) < static_cast<uint8_t>(ui.console_min_level)) {
                    continue;
                }
                ImVec4 col(0.86f, 0.88f, 0.90f, 1.0f);
                if (e.level == core::LogLevel::Warn) {
                    col = ImVec4(0.95f, 0.80f, 0.30f, 1.0f);
                } else if (e.level >= core::LogLevel::Error) {
                    col = ImVec4(0.96f, 0.35f, 0.35f, 1.0f);
                }
                const auto lname = core::log_level_name(e.level);
                ImGui::TextColored(col, "[%llu][%.*s][%s] %s",
                                   static_cast<unsigned long long>(e.frame_index),
                                   static_cast<int>(lname.size()), lname.data(), e.category.c_str(),
                                   e.message.c_str());
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace astral::editor::detail
