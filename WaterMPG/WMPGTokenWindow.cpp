#include "WMPGTokenWindow.h"

#include "imgui.h"

bool WMPGTokenWindow::Draw(bool& open)
	{
	if (!open)
		return false;

	ImGui::SetNextWindowSize(ImVec2(600.0f, 180.0f), ImGuiCond_FirstUseEver);
	ImGui::Begin("Token MPG");

	if (ImGui::InputText("Token", m_tokenBuffer, sizeof(m_tokenBuffer)))
		m_error.clear();

	bool validated = false;

	if (ImGui::Button("Valider"))
		{
		if (CheckToken())
			{
			m_token = m_tokenBuffer;
			m_error.clear();
			open = false;
			validated = true;
			}
		else
			m_error = "Token invalide.";
		}

	if (!m_error.empty())
		ImGui::TextUnformatted(m_error.c_str());

	ImGui::End();

	return validated;
	}

bool WMPGTokenWindow::CheckToken()
	{
	return true;
	}