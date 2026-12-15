#pragma once

// Cotation heuristique par "valeur au-dessus du remplacant" (methode classique
// des drafts aux encheres en fantasy) :
//
//  1. Par poste, on estime combien de joueurs seront achetes dans la ligue
//     (nombre de coachs x joueurs par coach). Le dernier achete fixe le niveau
//     "remplacant".
//  2. L'argent disponible dans la ligue au-dela des cotes est reparti entre les
//     joueurs achetes au prorata de (note - note du remplacant)^exposant :
//     c'est la valeur juste du joueur pour nous.
//  3. On estime le prix de marche : cote + prime de concurrence, qui depend du
//     nombre de coachs, de la popularite (cote) du joueur et du tour de mercato.
//  4. La fourchette combine les deux, puis elle est plafonnee par ce qu'on peut
//     engager a ce tour (budget restant - reserve pour completer l'effectif minimal).

#include "WMPGPricing.h"

class WMPGValuePricingModel : public WMPGPricingModel
	{
	public:
		WMPGValuePricingModel();

		std::string GetId() const override { return "valueOverReplacement"; }
		std::string GetName() const override { return "Valeur au-dessus du remplacant"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		std::vector<WMPGBidRange> Price(const WMPGPricingInput& input) override;

	private:
		WMPGParameterSet m_parameters;
	};
