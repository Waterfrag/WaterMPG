#include "WMPGSettingsPanel.h"

#include "WMPGAppState.h"
#include "WMPGParameterEditor.h"

#include <imgui.h>

#include <string>

WMPGSettingsPanel::WMPGSettingsPanel(WMPGAppState& state)
	: Water::WUIPanel("SettingsPanel", "Parametres", false),
	m_state(state)
	{
	}

// Onglet d'une etape du pipeline (Module : WMPGModuleList<...> du moteur).
template <typename Module>
void WMPGSettingsPanel::DrawModuleTab(const char* tabLabel, const char* comboLabel, Module& modules)
	{
	if (!ImGui::BeginTabItem(tabLabel))
		return;

	// Choix de l'implementation (utile des qu'il en existe plusieurs).
	if (modules.Count() > 1)
		{
		if (ImGui::BeginCombo(comboLabel, modules.Selected().GetName().c_str()))
			{
			for (std::size_t i = 0; i < modules.Count(); ++i)
				if (ImGui::Selectable(modules.At(i).GetName().c_str(), i == modules.GetSelectedIndex()))
					{
					modules.Select(i);
					m_state.OnParametersEdited();
					}

			ImGui::EndCombo();
			}
		}
	else
		ImGui::Text("%s", modules.Selected().GetName().c_str());

	const std::string description = modules.Selected().GetDescription();
	if (!description.empty())
		{
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("%s", description.c_str());
		ImGui::PopStyleColor();
		}

	if (ImGui::SmallButton("Valeurs par defaut"))
		{
		modules.Selected().GetParameters().ResetToDefaults();
		m_state.OnParametersEdited();
		}

	ImGui::Separator();

	if (ImGui::BeginChild("##Parameters"))
		{
		if (WMPGDrawParameterSet(modules.Selected().GetParameters()))
			m_state.OnParametersEdited();
		}
	ImGui::EndChild();

	ImGui::EndTabItem();
	}

void WMPGSettingsPanel::DrawContent()
	{
	WMPGMercatoEngine& engine = m_state.engine;

	if (ImGui::Checkbox("Recalcul automatique", &m_state.autoRecalculate))
		m_state.SaveSettings();
	ImGui::SameLine();

	ImGui::BeginDisabled(!engine.HasData());
	if (ImGui::Button("Recalculer"))
		m_state.Recalculate();
	ImGui::EndDisabled();

	if (engine.HasResults())
		{
		ImGui::SameLine();
		ImGui::TextDisabled("(%.0f ms)", engine.GetLastRunMilliseconds());
		}

	if (!engine.GetLastError().empty())
		ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", engine.GetLastError().c_str());

	ImGui::TextDisabled("Survoler un parametre pour son explication. Double clic droit : valeur par defaut.");

	if (ImGui::BeginTabBar("##ModuleTabs"))
		{
		DrawModuleTab("Evaluation", "Evaluateur", engine.GetEvaluators());
		DrawModuleTab("Cotation", "Modele de cotation", engine.GetPricingModels());
		DrawModuleTab("Effectif", "Optimiseur", engine.GetOptimizers());
		DrawModuleTab("Composition", "Optimiseur de compo", engine.GetLineupOptimizers());

		if (ImGui::BeginTabItem("Fichier"))
			{
			ImGui::TextWrapped("Les parametres sont enregistres automatiquement dans :");
			ImGui::TextWrapped("%s", m_state.GetSettingsPath().string().c_str());
			ImGui::Spacing();

			if (ImGui::Button("Recharger le fichier"))
				{
				m_state.LoadSettings();
				m_state.Recalculate();
				}

			ImGui::SameLine();

			if (ImGui::Button("Tout remettre par defaut"))
				ImGui::OpenPopup("##ConfirmReset");

			if (ImGui::BeginPopup("##ConfirmReset"))
				{
				ImGui::TextUnformatted("Remettre tous les parametres a leur valeur par defaut ?");
				if (ImGui::Button("Oui"))
					{
					m_state.ResetAllSettings();
					ImGui::CloseCurrentPopup();
					}
				ImGui::SameLine();
				if (ImGui::Button("Non"))
					ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				}

			ImGui::Spacing();
			ImGui::TextWrapped("Cache des donnees MPG : %s", (m_state.GetDataDirectory() / "cache").string().c_str());

			ImGui::EndTabItem();
			}

		ImGui::EndTabBar();
		}
	}
