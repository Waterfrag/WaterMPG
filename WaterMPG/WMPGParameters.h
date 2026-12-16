#pragma once

// Parametres generiques des modules du pipeline (evaluation, cotation, optimisation).
// Chaque module declare ses parametres ici : l'UI les affiche et la configuration
// les sauvegarde sans rien connaitre du module. Ajouter ou remplacer un module
// ne demande donc aucune modification de l'UI ni de la persistance.

#include <cstddef>
#include <map>
#include <string>
#include <vector>

class WMPGJsonWriter;

namespace Water { class WUJson; }

enum class WMPGParameterType
	{
	Float,
	Int,
	Bool
	};

struct WMPGParameter
	{
	std::string id;
	std::string label;
	std::string description;

	// Regroupement dans l'UI. Si tous les parametres d'un groupe ont un
	// rowLabel et un columnLabel, le groupe est affiche sous forme de tableau.
	std::string group;
	std::string rowLabel;
	std::string columnLabel;

	WMPGParameterType type = WMPGParameterType::Float;

	double value = 0.0;
	double defaultValue = 0.0;
	double minimum = 0.0;
	double maximum = 1.0;
	};

class WMPGParameterSet
	{
	public:
		WMPGParameter& AddFloat(const std::string& id, const std::string& label, double defaultValue, double minimum, double maximum, const std::string& description = {});
		WMPGParameter& AddInt(const std::string& id, const std::string& label, int defaultValue, int minimum, int maximum, const std::string& description = {});
		WMPGParameter& AddBool(const std::string& id, const std::string& label, bool defaultValue, const std::string& description = {});

		// Groupe applique aux parametres ajoutes ensuite.
		void SetCurrentGroup(const std::string& group) { m_currentGroup = group; }

		bool Contains(const std::string& id) const;

		// Lecture : leve std::logic_error si l'identifiant est inconnu (erreur de programmation).
		double Get(const std::string& id) const;
		int GetInt(const std::string& id) const;     // Arrondi a l'entier le plus proche.
		bool GetBool(const std::string& id) const;   // Vrai si la valeur >= 0,5.

		// Ecriture : identifiant inconnu ignore ; valeur arrondie (Int, Bool) puis bornee a [minimum, maximum].
		void Set(const std::string& id, double value);

		std::vector<WMPGParameter>& GetParameters() { return m_parameters; }
		const std::vector<WMPGParameter>& GetParameters() const { return m_parameters; }

		void ResetToDefaults();

		void WriteJson(WMPGJsonWriter& writer) const;
		void ReadJson(const Water::WUJson& json);

	private:
		WMPGParameter& Add(WMPGParameter parameter);
		const WMPGParameter* Find(const std::string& id) const;

		std::vector<WMPGParameter> m_parameters;
		std::map<std::string, std::size_t> m_index;
		std::string m_currentGroup;
	};
