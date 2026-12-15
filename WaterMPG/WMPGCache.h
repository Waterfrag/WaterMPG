#pragma once

// Cache local des reponses de l'API (fichiers JSON bruts).
// Permet de ne pas re-telecharger les donnees a chaque lancement, de garder un
// historique, et d'inspecter les reponses brutes de l'API.

#include <filesystem>
#include <optional>
#include <string>

class WMPGCache
	{
	public:
		explicit WMPGCache(std::filesystem::path directory);

		// Contenu du cache s'il existe et a moins de maxAgeSeconds (< 0 : pas de limite d'age).
		std::optional<std::string> Get(const std::string& key, long long maxAgeSeconds) const;

		void Put(const std::string& key, const std::string& content) const;

		const std::filesystem::path& GetDirectory() const { return m_directory; }

		static std::string SanitizeKey(const std::string& key);

	private:
		std::filesystem::path GetPath(const std::string& key) const;

		std::filesystem::path m_directory;
	};

// Dossier des donnees de l'application (cache, configuration), a cote de l'executable.
std::filesystem::path WMPGGetDataDirectory();
