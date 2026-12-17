#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>

namespace LeviTest {

    class HeadlessImGuiHarness {
    public:
        HeadlessImGuiHarness() {
            IMGUI_CHECKVERSION();
            previousContext_ = ImGui::GetCurrentContext();
            context_ = ImGui::CreateContext();
            ImGui::SetCurrentContext(context_);

            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.ConfigInputTrickleEventQueue = false;
            io.DisplaySize = ImVec2(1280.0f, 900.0f);
            io.DeltaTime = 1.0f / 60.0f;

            unsigned char* pixels = nullptr;
            int width = 0;
            int height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            io.Fonts->SetTexID((ImTextureID)(std::intptr_t)1);
            ImGui::StyleColorsDark();
            ImGui::GetStyle().AntiAliasedLines = false;
        }

        ~HeadlessImGuiHarness() {
            if (context_) {
                ImGui::SetCurrentContext(context_);
                ImGui::DestroyContext(context_);
            }
            ImGui::SetCurrentContext(previousContext_);
        }

        HeadlessImGuiHarness(const HeadlessImGuiHarness&) = delete;
        HeadlessImGuiHarness& operator=(const HeadlessImGuiHarness&) = delete;

        void stepFrame(const std::function<void()>& renderFn, float deltaTime = 1.0f / 60.0f) {
            ImGui::SetCurrentContext(context_);
            ImGui::GetIO().DeltaTime = deltaTime;
            ImGui::NewFrame();
            renderFn();
            ImGui::Render();
        }

        void idleFrames(int count, const std::function<void()>& renderFn) {
            for (int i = 0; i < count; ++i) {
                stepFrame(renderFn);
            }
        }

        static ImGuiID computeScopedId(ImGuiWindow* window, std::initializer_list<const char*> scopes,
                                       const char* leafLabel) {
            if (!window) return 0;
            ImGuiID seed = window->ID;
            for (const char* scope : scopes) {
                seed = ImHashStr(scope, 0, seed);
            }
            return ImHashStr(leafLabel, 0, seed);
        }

        static ImGuiID computePointerId(ImGuiWindow* window, const void* ptr) {
            if (!window) return 0;
            return ImHashData(&ptr, sizeof(ptr), window->ID);
        }

        std::optional<ImRect> locateItemRect(ImGuiID itemId, const std::function<void()>& renderFn) {
            if (itemId == 0) return std::nullopt;
            ImGui::SetCurrentContext(context_);
            ImGui::DebugLocateItem(itemId);
            stepFrame(renderFn);

            ImDrawList* fg = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
            if (!fg || fg->VtxBuffer.empty()) return std::nullopt;

            constexpr ImU32 kLocateColor = IM_COL32(0, 255, 0, 255);
            float minX = FLT_MAX;
            float minY = FLT_MAX;
            float maxX = -FLT_MAX;
            float maxY = -FLT_MAX;
            int matchCount = 0;

            // DebugLocateItemResolveWithLastItem appends a 1px non-AA green rectangle (expanded by 3 px,
            // 8 vertices spanning +/-0.5 px stroke) before the connector line from MousePos.
            for (int i = 0; i < fg->VtxBuffer.Size && matchCount < 8; ++i) {
                const ImDrawVert& v = fg->VtxBuffer[i];
                if (v.col == kLocateColor) {
                    minX = std::min(minX, v.pos.x);
                    minY = std::min(minY, v.pos.y);
                    maxX = std::max(maxX, v.pos.x);
                    maxY = std::max(maxY, v.pos.y);
                    ++matchCount;
                }
            }

            if (matchCount < 8) return std::nullopt;
            return ImRect(ImVec2(minX + 3.5f, minY + 3.5f), ImVec2(maxX - 3.5f, maxY - 3.5f));
        }

        void moveMouse(ImVec2 pos, const std::function<void()>& renderFn) {
            ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
            stepFrame(renderFn);
        }

        void clickAt(ImVec2 pos, ImGuiMouseButton button, const std::function<void()>& renderFn) {
            ImGuiIO& io = ImGui::GetIO();
            // Advance past MouseDoubleClickTime so distinct single clicks at the same
            // coordinates are never coalesced into an unintended double-click.
            io.AddMousePosEvent(pos.x, pos.y);
            stepFrame(renderFn, 0.4f);
            io.AddMouseButtonEvent(button, true);
            stepFrame(renderFn);
            io.AddMouseButtonEvent(button, false);
            stepFrame(renderFn);
        }

        void dragHorizontal(ImVec2 startPos, float deltaX, const std::function<void()>& renderFn, int steps = 4) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent(startPos.x, startPos.y);
            stepFrame(renderFn);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            stepFrame(renderFn);
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                io.AddMousePosEvent(startPos.x + deltaX * t, startPos.y);
                stepFrame(renderFn);
            }
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            stepFrame(renderFn);
        }

        void pressKey(ImGuiKey key, const std::function<void()>& renderFn) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddKeyEvent(key, true);
            stepFrame(renderFn);
            io.AddKeyEvent(key, false);
            stepFrame(renderFn);
        }

        void replaceTextInInput(ImVec2 inputCenter, const std::string& newText, bool commitWithEnter,
                                const std::function<void()>& renderFn) {
            clickAt(inputCenter, ImGuiMouseButton_Left, renderFn);

            ImGuiIO& io = ImGui::GetIO();
            // Select all existing text (Ctrl+A) and replace with newText (or Backspace if empty).
            io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_A, true);
            stepFrame(renderFn);
            io.AddKeyEvent(ImGuiKey_A, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
            stepFrame(renderFn);

            if (newText.empty()) {
                pressKey(ImGuiKey_Backspace, renderFn);
            } else {
                io.AddInputCharactersUTF8(newText.c_str());
                stepFrame(renderFn);
            }

            if (commitWithEnter) {
                pressKey(ImGuiKey_Enter, renderFn);
            } else {
                pressKey(ImGuiKey_Escape, renderFn);
            }
        }

        void dropExternalAssetPayload(ImVec2 targetCenter, const std::string& payloadText,
                                      const std::function<void()>& renderFn) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent(targetCenter.x, targetCenter.y);
            stepFrame(renderFn);

            // Start an external drag source while holding left mouse button over targetCenter,
            // then release on the next frame so AcceptDragDropPayload delivers the payload.
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            stepFrame([&]() {
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
                    ImGui::SetDragDropPayload("LEVI_ASSET_PATH", payloadText.c_str(), payloadText.size() + 1);
                    ImGui::EndDragDropSource();
                }
                renderFn();
            });

            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            stepFrame([&]() {
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
                    ImGui::SetDragDropPayload("LEVI_ASSET_PATH", payloadText.c_str(), payloadText.size() + 1);
                    ImGui::EndDragDropSource();
                }
                renderFn();
            });
            stepFrame(renderFn);
        }

        static ImGuiWindow* findOpenPopupWindow() {
            ImGuiContext& g = *GImGui;
            if (g.OpenPopupStack.empty()) return nullptr;
            return g.OpenPopupStack.back().Window;
        }

    private:
        ImGuiContext* context_ = nullptr;
        ImGuiContext* previousContext_ = nullptr;
    };

} // namespace LeviTest
