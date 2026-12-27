#include "common.hpp"
#include "StreamerMode.hpp"
#include "reclasses/CTFPartyClient.hpp"

namespace streamer
{
namespace
{
settings::Int level{ "name.streamer-mode", "0" };
settings::Int style{ "name.streamer-style", "0" };
settings::Boolean hide_chat{ "name.streamer-hide-chat", "false" };
Aliases aliases;

// Persona and menu lookups can run on different threads. Cache only the
// relationships we actually need; player-list tags are checked on every call.
struct relationships
{
    Timer refresh;
    std::unordered_map<unsigned, bool> friends;
    std::optional<std::vector<unsigned>> party;

    Relation resolve(unsigned account, int mode)
    {
        if (!account || !g_ISteamUser)
            return Relation::Unknown;
        const auto self = g_ISteamUser->GetSteamID();
        if (!self.GetAccountID())
            return Relation::Unknown;
        if (account == self.GetAccountID())
            return Relation::Local;
        if (mode < static_cast<int>(Relation::Friend))
            return Relation::Player;

        // AccessData would insert a new record for every persona request.
        const auto it = playerlist::data.find(account);
        const auto tag = it == playerlist::data.end() ? playerlist::k_EState::DEFAULT : it->second.state;
        if (tag == playerlist::k_EState::FRIEND)
            return Relation::Friend;

        if (refresh.test_and_set(1000))
        {
            friends.clear();
            party.reset();
        }
        if (g_ISteamFriends)
        {
            auto [entry, inserted] = friends.try_emplace(account, false);
            if (inserted)
                entry->second = g_ISteamFriends->GetFriendRelationship(CSteamID(account, self.GetEUniverse(), k_EAccountTypeIndividual)) == k_EFriendRelationshipFriend;
            if (entry->second)
                return Relation::Friend;
        }

        if (mode < static_cast<int>(Relation::Party))
            return Relation::Player;
        if (tag == playerlist::k_EState::PARTY)
            return Relation::Party;
        if (!party)
        {
            auto *client = re::CTFPartyClient::GTFPartyClient();
            party = client ? client->GetPartySteamIDs() : std::vector<unsigned>{};
        }
        return std::find(party->begin(), party->end(), account) != party->end() ? Relation::Party : Relation::Player;
    }
};

thread_local relationships roster;

void reset()
{
    aliases.reset();
    roster = {};
}

InitRoutine init([]()
                 {
                     EC::Register(EC::LevelInit, reset, "streamer_level_init");
                     EC::Register(EC::LevelShutdown, reset, "streamer_level_shutdown");
                 });
} // namespace

bool enabled()
{
    return *level > 0;
}

bool hideChat()
{
    return enabled() && *hide_chat;
}

mask forPlayer(unsigned account, int user_id)
{
    const int mode = *level;
    if (mode <= 0)
        return {};
    const auto selected = static_cast<Style>(*style);
    const bool neutral_all = mode >= static_cast<int>(Relation::Player) && selected == Style::Neutral;
    const auto relation = neutral_all ? Relation::Player : roster.resolve(account, mode);
    return aliases.lookup(mode, selected, relation, account, user_id);
}

const char *displayName(const player_info_s &info)
{
    return forPlayer(info.friendsID, info.userID).nameOr(info.name);
}
} // namespace streamer
