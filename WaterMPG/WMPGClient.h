#pragma once

#include "WMPGCompetition.h"
#include "WUcURL.h"

#include <string>
#include <vector>

class WMPGClient
	{
	public:
		WMPGClient() = default;

		void SetToken(const std::string& token);
		const std::string& GetToken() const { return m_token; }

		bool IsAuthenticated() const { return !m_token.empty(); }

		std::vector<WMPGCompetition> GetDashboard();

		// Tournois publics ouverts (/contest/first-public-contests puis /contest/mixed-public-contests).
		std::vector<WMPGCompetition> GetPublicTournaments();

		// Requete authentifiee : https://api.mpg.football{path}
		std::string GetAuthenticated(const std::string& path) const;

		// Donnees publiques (sans authentification) : https://api.mpg.football/api/data{path}
		std::string GetPublic(const std::string& path) const;

	private:
		std::string Get(const std::string& url, bool authenticated) const;
		Water::WUcURLHeaders GetHeaders(bool authenticated) const;

		static constexpr const char* API_BASE_URL = "https://api.mpg.football";
		static constexpr const char* PUBLIC_DATA_PATH = "/api/data";

		std::string m_token;
	};
