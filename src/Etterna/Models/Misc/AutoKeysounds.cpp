/*
 * This class handles two things: auto-play preload, and runtime auto-play
 * sounds.
 *
 * On song start, all autoplay sounds and the main BGM track (if any) are
 * combined into a single chain, which is used as the song background.  Sounds
 * added this way are removed from the NoteData.
 *
 * Any sounds not added to the sound chain and any autoplay sounds added to the
 * NoteData during play (usually due to battle mode mods) are played
 * dynamically, via Update().
 *
 * Note that autoplay sounds which are played before the BGM starts will never
 * be placed in the sound chain, since the sound chain becomes the BGM; the BGM
 * can't play sound before it starts.  These sounds will be left in the
 * NoteData, and played as dynamic sounds; this means that they don't get robust
 * sync.  This isn't a problem for imported BMS files, which don't have an
 * offset value, but it's annoying.
 */

#include "Etterna/Globals/global.h"
#include "AutoKeysounds.h"
#include "Core/Services/Locator.hpp"
#include "Etterna/Singletons/GameState.h"
#include "Etterna/Singletons/PrefsManager.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderOSU.h"
#include "Etterna/Models/NoteLoaders/OsuSoundRules.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "RageUtil/Sound/RageSoundManager.h"
#include "RageUtil/Sound/RageSoundReader_Chain.h"
#include "RageUtil/Sound/RageSoundReader_ChannelSplit.h"
#include "RageUtil/Sound/RageSoundReader_Extend.h"
#include "RageUtil/Sound/RageSoundReader_FileReader.h"
#include "RageUtil/Sound/RageSoundReader_Merge.h"
#include "RageUtil/Sound/RageSoundReader_Pan.h"
#include "RageUtil/Sound/RageSoundReader_PitchChange.h"
#include "RageUtil/Sound/RageSoundReader_PostBuffering.h"
#include "RageUtil/Sound/RageSoundReader_ThreadedBuffer.h"
#include "Etterna/Models/Songs/Song.h"
#include "RageUtil/Utils/RageUtil.h"

#include <algorithm>

void
AutoKeysounds::Load(PlayerNumber pn, const NoteData& ndAutoKeysoundsOnly)
{
	m_ndAutoKeysoundsOnly = ndAutoKeysoundsOnly;
}

void
AutoKeysounds::LoadAutoplaySoundsInto(RageSoundReader_Chain* pChain)
{
	//
	// Load sounds.
	//
	Song* pSong = GAMESTATE->m_pCurSong;
	auto sSongDir = pSong->GetSongDir();

	/*
	 * Add all current autoplay sounds in both players to the chain.
	 */
	auto iNumTracks = m_ndAutoKeysoundsOnly.GetNumTracks();
	for (auto t = 0; t < iNumTracks; t++) {
		auto iRow = -1;
		for (;;) {
			/* Find the next row that either player has a note on. */
			auto iNextRow = INT_MAX;
			// XXX Hack. Enabled players need not have their own note data.
			if (!(t >= m_ndAutoKeysoundsOnly.GetNumTracks())) {
				auto iNextRowForPlayer = iRow;
				/* XXX: If a BMS file only has one tap note per track,
				 * this will prevent any keysounds from loading.
				 * This leads to failure later on.
				 * We need a better way to prevent this. */
				if (m_ndAutoKeysoundsOnly.GetNextTapNoteRowForTrack(
					  t, iNextRowForPlayer))
					iNextRow = std::min(iNextRow, iNextRowForPlayer);
			}

			if (iNextRow == INT_MAX)
				break;
			iRow = iNextRow;

			TapNote tn;
			tn = m_ndAutoKeysoundsOnly.GetTapNote(t, iRow);

			if (tn == TAP_EMPTY)
				continue;

			ASSERT(tn.type == TapNoteType_AutoKeysound);
			if (tn.iKeysoundIndex >= 0) {
				auto sKeysoundFilePath =
				  sSongDir + pSong->m_vsKeysoundFile[tn.iKeysoundIndex];
				auto fSeconds = GAMESTATE->m_pCurSteps->GetTimingData()
								  ->GetTimeFromRowFastNoOffset(iRow) +
								SOUNDMAN->GetPlayLatency();

				float fPan = 0;
				auto iIndex = pChain->LoadSound(sKeysoundFilePath);
				pChain->AddSound(iIndex, fSeconds, fPan);
			}
		}
	}
}

void
AutoKeysounds::LoadStoryboardSoundsInto(RageSoundReader_Chain* pChain)
{
	if (GAMESTATE->m_pCurSteps == nullptr) {
		return;
	}
	const auto sChartPath = GAMESTATE->m_pCurSteps->GetFilename();
	if (make_lower(GetExtension(sChartPath)) != "osu") {
		return;
	}

	// Storyboard sounds are not in the note data (they would count as notes
	// in the chart key and the score total), so they are read from the chart
	// file. Their chain time is the time the chart gives, which is audio time
	// and needs no beat conversion. Music joins the chain at 0 without the
	// play latency, so samples over music take none either; a song without
	// music shifts them like auto keysounds, in step with hit-note sounds.
	const auto sounds = OsuLoader::LoadStoryboardSounds(sChartPath);
	if (sounds.empty()) {
		return;
	}

	// The preference is read here, as the song loads, so it must be set
	// before then to apply to this song.
	const auto bHasMusic = m_pSharedSound != nullptr;
	if (!OsuSoundRules::storyboardSoundsPlay(PREFSMAN->ChartHitSounds,
											 bHasMusic)) {
		Locator::getLogger()->info(
		  "Left out {} storyboard sounds of {}: chart hit sounds are off",
		  sounds.size(),
		  sChartPath);
		return;
	}

	const auto sChartDir = Dirname(sChartPath);
	const auto fLatency = bHasMusic ? 0.0 : SOUNDMAN->GetPlayLatency();
	Locator::getLogger()->info(
	  "Added {} storyboard sounds of {} to the sound chain",
	  sounds.size(),
	  sChartPath);
	for (const auto& sound : sounds) {
		const auto iIndex = pChain->LoadSound(sChartDir + sound.file);
		const auto fSeconds =
		  OsuSoundRules::chainStartSeconds(sound.timeMs, fLatency);
		pChain->AddSound(iIndex, static_cast<float>(fSeconds), 0.0f);
	}
}

void
AutoKeysounds::LoadTracks(const Song* pSong,
						  RageSoundReader*& pShared,
						  RageSoundReader*& pPlayer1)
{
	pPlayer1 = nullptr;
	pShared = nullptr;

	std::vector<std::string> vsMusicFile;
	const auto sMusicPath = GAMESTATE->m_pCurSteps->GetMusicPath();

	if (!sMusicPath.empty())
		vsMusicFile.push_back(sMusicPath);

	std::vector<RageSoundReader*> vpSounds;
	for (auto& s : vsMusicFile) {
		std::string sError;
		RageSoundReader* pSongReader =
		  RageSoundReader_FileReader::OpenFile(s, sError);
		vpSounds.push_back(pSongReader);
	}

	// FinishLoading adds the read-ahead buffer, above the sound chain when
	// the song has one, so the music returned here reads from its decoder
	// directly.
	if (vpSounds.size() == 1) {
		pShared = new RageSoundReader_Extend(vpSounds[0]);
	} else if (!vpSounds.empty()) {
		auto* pMerge = new RageSoundReader_Merge;

		for (auto& so : vpSounds)
			pMerge->AddSound(so);
		pMerge->Finish(SOUNDMAN->GetDriverSampleRate());

		pShared = new RageSoundReader_Extend(pMerge);
	}

	return;
}

void
AutoKeysounds::FinishLoading()
{
	m_sSound.Unload();

	Song* pSong = GAMESTATE->m_pCurSong;

	std::vector<RageSoundReader*> apSounds;
	LoadTracks(pSong, m_pSharedSound, m_pPlayerSounds);

	// Load autoplay sounds, if any.
	{
		auto* pChain = new RageSoundReader_Chain;
		pChain->SetPreferredSampleRate(SOUNDMAN->GetDriverSampleRate());
		LoadAutoplaySoundsInto(pChain);
		LoadStoryboardSoundsInto(pChain);

		const auto bHasMusic = m_pSharedSound != nullptr;

		// A song without a music file has no shared sound, so its chain
		// stands in for the music even when it holds no sound at all.
		// RageSoundReader_Extend pads the end of the chain with silence under
		// the Continue stop mode, which is how the song position keeps moving.
		if (pChain->GetNumSounds() > 0 || !bHasMusic) {
			if (bHasMusic) {
				// The chain plays copies of its sounds, made afresh on every
				// seek, so the exact-seek setting gameplay asks for must be on
				// the music it copies from.
				m_pSharedSound->SetProperty("AccurateSync", 1.0F);
				auto iIndex = pChain->LoadSound(m_pSharedSound);
				pChain->AddSound(iIndex, 0.0f, 0);
			}
			pChain->Finish();
			m_pSharedSound = new RageSoundReader_Extend(pChain);
		} else {
			delete pChain;
		}

		// The read-ahead buffer wraps the music, and its chain when it has
		// one. The chain ends a sound on any negative read, and an empty
		// buffer answers WOULD_BLOCK, so music buffered inside the chain
		// would end at its first read. The buffer stays below the effects
		// filters, so effects aren't delayed. A chain without music plays
		// unbuffered.
		if (bHasMusic) {
			m_pSharedSound = new RageSoundReader_ThreadedBuffer(m_pSharedSound);
		}
	}
	ASSERT_M(m_pSharedSound != nullptr,
			 ssprintf("No keysounds were loaded for the song %s!",
					  pSong->m_sMainTitle.c_str()));

	m_pSharedSound = new RageSoundReader_PitchChange(m_pSharedSound);
	m_pSharedSound = new RageSoundReader_PostBuffering(m_pSharedSound);
	m_pSharedSound = new RageSoundReader_Pan(m_pSharedSound);
	apSounds.push_back(m_pSharedSound);

	if (m_pPlayerSounds != nullptr) {
		m_pPlayerSounds = new RageSoundReader_PitchChange(m_pPlayerSounds);
		m_pPlayerSounds = new RageSoundReader_PostBuffering(m_pPlayerSounds);
		m_pPlayerSounds = new RageSoundReader_Pan(m_pPlayerSounds);
		apSounds.push_back(m_pPlayerSounds);
	}

	if (apSounds.size() > 1) {
		auto* pMerge = new RageSoundReader_Merge;

		for (auto& ps : apSounds) {
			pMerge->AddSound(ps);
		}

		pMerge->Finish(SOUNDMAN->GetDriverSampleRate());

		m_pChain = pMerge;
	} else {
		ASSERT(!apSounds.empty());
		m_pChain = apSounds[0];
	}

	m_sSound.LoadSoundReader(m_pChain);
}

void
AutoKeysounds::Update(float fDelta)
{
	// Play keysounds for crossed rows.
	/*
		bool bCrossedABeat = false;
		{
			float fPositionSeconds = GAMESTATE->m_fMusicSeconds;
			float fSongBeat = GAMESTATE->m_pCurSong->GetBeatFromElapsedTime(
	   fPositionSeconds );

			int iRowNow = BeatToNoteRow( fSongBeat );
			iRowNow = max( 0, iRowNow );
			static int iRowLastCrossed = 0;

			float fBeatLast = roundf(NoteRowToBeat(iRowLastCrossed));
			float fBeatNow = roundf(NoteRowToBeat(iRowNow));

			bCrossedABeat = fBeatLast != fBeatNow;

			FOREACH_EnabledPlayer( pn )
			{
				const NoteData &nd = m_ndAutoKeysoundsOnly[pn];

				for( int t=0; t<nd.GetNumTracks(); t++ )
				{
					FOREACH_NONEMPTY_ROW_IN_TRACK_RANGE( nd, t, r,
	   iRowLastCrossed+1, iRowNow )
					{
						const TapNote &tn = nd.GetTapNote( t, r );
						ASSERT( tn.type == TapNoteType_AutoKeysound );
						if( tn.bKeysound )
							m_vKeysounds[tn.iKeysoundIndex].Play();
					}
				}
			}

			iRowLastCrossed = iRowNow;
		}
	*/
}
