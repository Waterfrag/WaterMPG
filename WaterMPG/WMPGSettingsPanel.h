#pragma once

#include <WUIPanel.h>

class WMPGAppState;

// Parametres de l'evaluation, de la cotation et de l'optimisation : un onglet par etape
// du pipeline (Evaluation, Cotation, Effectif, Composition) avec le choix du module et
// l'edition de ses parametres, plus l'onglet Fichier (settings.json, remise a zero).
// Chaque modification validee est sauvegardee aussitot dans settings.json et relance le
// pipeline mercato si le recalcul automatique est actif. La preparation de match et le
// post mortem ne sont pas relances : ils lisent les reglages de compo a leur prochain calcul.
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
