#include "WMPGApplication.h"
#include <imgui.h>

WMPGApplication::WMPGApplication():
	m_layout("Main"),
	m_showTokenWindow(true)
	{

	}

bool WMPGApplication::Create()
	{
	if (!WUIApplication::Create(L"WaterMPG", 1280, 720))
		return false;

	return true;
	}

int WMPGApplication::Run()
	{
	return WUIApplication::Run(
		[this]()
		{
		Draw();
		},
		[this]()
		{
		DrawMenu();
		});
	}

void WMPGApplication::Recalculate()
	{
	}

void WMPGApplication::SetupLayout()
	{
	auto root = m_layout.Root();
	}

void WMPGApplication::Draw()
	{
	if (m_showTokenWindow)
		{
		if (m_tokenWindow.Draw(m_showTokenWindow))
			{
			m_token = m_tokenWindow.GetToken();
			SetupLayout();
			}
		return;
		}

	m_layout.Draw();
	}

void WMPGApplication::DrawMenu()
	{
	if (m_showTokenWindow) return;
	if (ImGui::BeginMenu("Fichier"))
		{
		//if (ImGui::MenuItem("Nouveau"))
		//	WPNewFile();
		//if (ImGui::MenuItem("Ouvrir"))
		//	WPOpenFile();
		//if (ImGui::MenuItem("Enregistrer"))
		//	WPSaveFile();
		//if (ImGui::MenuItem("Enregistrer sous"))
		//	WPSaveFileAs();
		//if (ImGui::MenuItem("Quitter"))
		//	Close();

		ImGui::EndMenu();
		}

	if (ImGui::BeginMenu("Paramètres"))
		{

		ImGui::EndMenu();
		}

	if (ImGui::BeginMenu("Affichage"))
		{
		if (ImGui::MenuItem("Réinitialiser la disposition"))
			m_layout.Reset();

		ImGui::EndMenu();
		}
	}