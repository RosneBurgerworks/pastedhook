#include "common.hpp"
#include "soundcache.hpp"

#include <vector>



namespace soundcache
{
constexpr unsigned int EXPIRETIME = 10000;


boost::unordered_flat_map<int, SoundStruct> sound_cache;
static void CreateMove()
{
    if (CE_BAD(LOCAL_E))
        return;
    CUtlVector<SndInfo_t> sound_list;
    g_ISoundEngine->GetActiveSounds(sound_list);
    for (const auto &i : sound_list)
        cache_sound(i.m_pOrigin, i.m_nSoundSource);

    // Collect first, erase after: this is an open-addressing map, so erasing inside the loop can
    // relocate the remaining elements and leave the range-for walking freed slots.
    static std::vector<int> expired;
    expired.clear();
    for (auto const &[key, val] : sound_cache)
        if (val.last_update.check(EXPIRETIME) || (key <= g_IEngine->GetMaxClients() && !g_pPlayerResource->isAlive(key)))
            expired.push_back(key);
    for (int key : expired)
        sound_cache.erase(key);
}

static InitRoutine init([]() {
    EC::Register(EC::CreateMove, CreateMove, "CM_SoundCache");
    EC::Register(
        EC::LevelInit, []() { sound_cache.clear(); }, "soundcache_levelinit");
});
} // namespace soundcache
