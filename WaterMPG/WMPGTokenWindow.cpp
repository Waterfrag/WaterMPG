#include "WMPGTokenWindow.h"

#include "imgui.h"

bool WMPGTokenWindow::Draw()
	{
	ImGui::SetNextWindowSize(ImVec2(600.0f, 180.0f), ImGuiCond_FirstUseEver);
	ImGui::Begin("Token MPG");

	bool validated = ImGui::InputText("Token", m_tokenBuffer, sizeof(m_tokenBuffer), ImGuiInputTextFlags_EnterReturnsTrue);

	if (ImGui::Button("Valider"))
		validated = true;

	if (!m_error.empty())
		ImGui::TextWrapped("%s", m_error.c_str());

	ImGui::End();

	if (validated)
		m_error.clear();

	return validated;
	}
