#pragma once

#include <WUIPanel.h>

class WMPGAppState;

// Parametres de l'evaluation, de la cotation et de l'optimisation.
class WMPGSettingsPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGSettingsPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		template <typename Module>
		void DrawModuleTab(const char* tabLabel, const char* comboLabel, Module& modules);

		WMPGAppState& m_state;
	};
