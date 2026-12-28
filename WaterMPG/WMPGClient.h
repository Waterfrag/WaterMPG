#pragma once

// Client HTTP de l'API MPG non officielle (https://api.mpg.football).
//
// Couche la plus basse de la collecte : il ne fait qu'executer des GET (libcurl via
// Water::WUcURL), avec les en-tetes attendus par l'API (ceux de l'application web) et,
// pour les routes authentifiees, le token "Bearer" de l'utilisateur. Il ne met rien en
// cache : c'est le role de WMPGApiDataProvider (via WMPGCache).
//
// Seuls le dashboard et la liste des tournois publics sont interpretes ici (ecran de
// choix de la competition) ; tout le reste est lu par WMPGApiDataProvider.
// Toutes les methodes levent std::runtime_error en cas d'echec reseau, HTTP ou JSON.
//
// Le token est une simple chaine copiee : un WMPGClient peut etre copie pour etre utilise
// sur un autre thread sans partager son etat.

#include "WMPGCompetition.h"
#include "WUcURL.h"

#include <atomic>
#include <string>
#include <vector>

class WMPGClient
	{
	public:
		WMPGClient() = default;

		// Accepte le token tel que copie du navigateur (prefixe "Bearer", espaces, guillemets retires).
		void SetToken(const std::string& token);
		const std::string& GetToken() const { return m_token; }

		bool IsAuthenticated() const { return !m_token.empty(); }

		// Ligues et tournois de l'utilisateur (GET /dashboard, tuiles "league" et "tournament").
		std::vector<WMPGCompetition> GetDashboard() const;

		// Relit l'etat d'une ligue (divisionStatus, isLive) dans le dashboard : celui de la liste date de son dernier
		// affichage. Ligue absente du dashboard : inchangee. Leve une exception si la requete echoue.
		void RefreshLeagueState(WMPGCompetition& competition) const;

		// Tournois publics ouverts (/contest/first-public-contests puis /contest/mixed-public-contests).
		// Peut durer plusieurs dizaines de secondes (jusqu'a 21 requetes) : a appeler hors du thread de l'interface.
		// Leve une exception si la premiere liste echoue ; si la suite echoue, renvoie les tournois deja lus et remplit warning.
		std::vector<WMPGCompetition> GetPublicTournaments(std::string& warning, const std::atomic<bool>* cancelRequested = nullptr) const;

		// Requete authentifiee : https://api.mpg.football{path}
		std::string GetAuthenticated(const std::string& path) const;

		// Donnees publiques (sans authentification) : https://api.mpg.football/api/data{path}
		std::string GetPublic(const std::string& path) const;

	private:
		// GET brut : renvoie le corps de la reponse, leve une exception si erreur reseau ou code HTTP hors 2xx.
		std::string Get(const std::string& url, bool authenticated, int timeoutMs = 0) const;   // 0 : delai par defaut (30 s).
		Water::WUcURLHeaders GetHeaders(bool authenticated) const;

		static constexpr const char* API_BASE_URL = "https://api.mpg.football";
		static constexpr const char* PUBLIC_DATA_PATH = "/api/data";

		std::string m_token;
	};
