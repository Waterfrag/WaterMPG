#pragma once

// Chargement des donnees en arriere-plan (l'API peut demander des centaines de requetes).
//
// Un seul job a la fois, sur un std::thread dedie. L'interface interroge la tache a chaque image
// (IsRunning, GetProgress, TakeResult / TakeError) ; l'etat partage (etape, avancement, resultat,
// erreur) est protege par m_mutex. Le job ne doit rien partager d'autre avec l'interface : il recoit
// des copies de ses entrees (voir WMPGAppState::StartLoad).
// Annulation cooperative : le job teste cancelRequested et leve une exception pour s'arreter.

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
		~WMPGLoadTask();                // Demande l'annulation et attend la fin du thread.

		WMPGLoadTask(const WMPGLoadTask&) = delete;
		WMPGLoadTask& operator=(const WMPGLoadTask&) = delete;

		// Ignore si un job tourne deja. Efface le resultat et l'erreur precedents.
		void Start(Job job);
		void Cancel() { m_cancelRequested = true; }

		bool IsRunning() const { return m_running; }

		// Resultat termine (une seule fois). Un job termine donne soit un resultat, soit une erreur.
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
