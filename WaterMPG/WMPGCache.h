#pragma once

// Cache local des reponses de l'API (fichiers JSON bruts).
// Permet de ne pas re-telecharger les donnees a chaque lancement, de garder un
// historique, et d'inspecter les reponses brutes de l'API.
//
// Un fichier par cle : <dossier>/<cle nettoyee>.json (le contenu n'est pas forcement du JSON :
// ClubElo y range un texte "nom;pays;elo"). L'age d'une entree est la date de derniere
// ecriture du fichier ; la politique de fraicheur (duree de validite, secours sur une
// entree perimee) est decidee par l'appelant. Pas de purge automatique.
// Utilise par WMPGApiDataProvider (WaterMPGData/cache), WMPGStatsSource et WMPGClubEloSource.

#include <filesystem>
#include <optional>
#include <string>

class WMPGCache
	{
	public:
		explicit WMPGCache(std::filesystem::path directory);

		// Contenu du cache s'il existe et a moins de maxAgeSeconds (< 0 : pas de limite d'age).
		// maxAgeSeconds = 0 : seule une entree ecrite dans la seconde est acceptee (donc en pratique : relire la source).
		std::optional<std::string> Get(const std::string& key, long long maxAgeSeconds) const;

		// Ecriture atomique (fichier temporaire puis renommage) ; echec silencieux.
		void Put(const std::string& key, const std::string& content) const;

		const std::filesystem::path& GetDirectory() const { return m_directory; }

		// Nom de fichier a partir d'une cle : tout caractere hors [A-Za-z0-9-_] devient '_', les '_'
		// de tete sont retires (ex. "public/championship-clubs" -> "public_championship-clubs").
		static std::string SanitizeKey(const std::string& key);

	private:
		std::filesystem::path GetPath(const std::string& key) const;

		std::filesystem::path m_directory;
	};

// Dossier des donnees de l'application (cache, configuration), a cote de l'executable :
// <dossier de l'exe>/WaterMPGData (cree s'il n'existe pas ; repertoire courant si le chemin de l'exe est introuvable).
std::filesystem::path WMPGGetDataDirectory();
