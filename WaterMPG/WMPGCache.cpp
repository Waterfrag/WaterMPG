#include "WMPGCache.h"

// Cache disque des reponses brutes (voir WMPGCache.h).

#include <Windows.h>

#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>
#include <system_error>

WMPGCache::WMPGCache(std::filesystem::path directory)
	: m_directory(std::move(directory))
	{
	std::error_code error;
	std::filesystem::create_directories(m_directory, error);
	}

std::string WMPGCache::SanitizeKey(const std::string& key)
	{
	std::string result;
	result.reserve(key.size());

	for (const char character : key)
		{
		const unsigned char value = static_cast<unsigned char>(character);
		result += (std::isalnum(value) || character == '-' || character == '_') ? character : '_';
		}

	while (!result.empty() && result.front() == '_')
		result.erase(result.begin());

	return result.empty() ? "root" : result;
	}

std::filesystem::path WMPGCache::GetPath(const std::string& key) const
	{
	return m_directory / (SanitizeKey(key) + ".json");
	}

std::optional<std::string> WMPGCache::Get(const std::string& key, long long maxAgeSeconds) const
	{
	const std::filesystem::path path = GetPath(key);

	std::error_code error;
	if (!std::filesystem::exists(path, error))
		return std::nullopt;

	if (maxAgeSeconds >= 0)
		{
		const auto lastWrite = std::filesystem::last_write_time(path, error);
		if (error) return std::nullopt;

		const auto age = std::filesystem::file_time_type::clock::now() - lastWrite;
		if (std::chrono::duration_cast<std::chrono::seconds>(age).count() > maxAgeSeconds)
			return std::nullopt;
		}

	std::ifstream stream(path, std::ios::binary);
	if (!stream) return std::nullopt;

	std::ostringstream content;
	content << stream.rdbuf();
	return content.str();
	}

void WMPGCache::Put(const std::string& key, const std::string& content) const
	{
	const std::filesystem::path path = GetPath(key);
	// Fichier temporaire propre au thread : deux chargements en parallele (match en direct d'une autre
	// competition) peuvent ecrire la meme entree.
	const std::filesystem::path temporary = path.string() + "." + std::to_string(GetCurrentThreadId()) + ".tmp";

	{
	std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
	if (!stream) return;
	stream << content;
	}

	// Le renommage remplace l'ancienne entree : un lecteur ne voit jamais un fichier a moitie ecrit.
	std::error_code error;
	std::filesystem::rename(temporary, path, error);
	if (error)
		std::filesystem::remove(temporary, error);
	}

std::filesystem::path WMPGGetDataDirectory()
	{
	wchar_t buffer[MAX_PATH] = {};
	const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);

	std::filesystem::path directory = length > 0 ? std::filesystem::path(buffer).parent_path() : std::filesystem::current_path();
	directory /= "WaterMPGData";

	std::error_code error;
	std::filesystem::create_directories(directory, error);

	return directory;
	}
