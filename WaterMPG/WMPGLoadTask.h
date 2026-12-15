#pragma once

// Chargement des donnees en arriere-plan (l'API peut demander des centaines de requetes).

#include "WMPGDataProvider.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

class WMPGLoadTask
	{
	public:
		using Job = std::function<WMPGMercatoDataSet(const WMPGProgressCallback& progress, const std::atomic<bool>& cancelRequested)>;

		WMPGLoadTask() = default;
		~WMPGLoadTask();

		WMPGLoadTask(const WMPGLoadTask&) = delete;
		WMPGLoadTask& operator=(const WMPGLoadTask&) = delete;

		void Start(Job job);
		void Cancel() { m_cancelRequested = true; }

		bool IsRunning() const { return m_running; }

		// Resultat termine (une seule fois).
		std::optional<WMPGMercatoDataSet> TakeResult();
		std::optional<std::string> TakeError();

		void GetProgress(std::string& step, float& progress) const;

	private:
		void Join();

		std::thread m_thread;
		std::atomic<bool> m_running = false;
		std::atomic<bool> m_cancelRequested = false;

		mutable std::mutex m_mutex;
		std::string m_step;
		float m_progress = 0.0f;
		std::optional<WMPGMercatoDataSet> m_result;
		std::optional<std::string> m_error;
	};
