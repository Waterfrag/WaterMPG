#pragma once

// Ecriture JSON minimale (WUJson ne sait que lire).
//
// Ecrivain en flux : Begin/End imbriques, Key avant chaque valeur d'objet. Aucune verification de
// structure (l'appelant doit equilibrer Begin/End). Sert a settings.json (WMPGMercatoEngine,
// WMPGParameters) et aux corrections manuelles. Nombres non finis ecrits null.

#include <cstdint>
#include <string>
#include <vector>

class WMPGJsonWriter
	{
	public:
		explicit WMPGJsonWriter(bool pretty = true) : m_pretty(pretty) {}

		WMPGJsonWriter& BeginObject();
		WMPGJsonWriter& EndObject();
		WMPGJsonWriter& BeginArray();
		WMPGJsonWriter& EndArray();

		WMPGJsonWriter& Key(const std::string& key);

		WMPGJsonWriter& String(const std::string& value);
		WMPGJsonWriter& Number(double value);
		WMPGJsonWriter& Integer(int64_t value);
		WMPGJsonWriter& Bool(bool value);
		WMPGJsonWriter& Null();

		const std::string& GetString() const { return m_output; }

		static std::string Escape(const std::string& value);

	private:
		void BeforeValue();
		void NewLine();

		struct Scope
			{
			bool isObject = false;
			bool empty = true;
			};

		std::string m_output;
		std::vector<Scope> m_scopes;
		bool m_pendingKey = false;
		bool m_pretty = true;
	};
