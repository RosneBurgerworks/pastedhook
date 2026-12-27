#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

struct player_info_s;

namespace streamer
{
// The values are the minimum privacy level for each relationship. While a
// player is connecting we may have neither a working account ID nor a name.
enum class Relation
{
    Unknown = 0,
    Local   = 1,
    Friend  = 2,
    Party   = 3,
    Player  = 4
};

enum class Style
{
    Numbered = 0,
    Neutral  = 1,
    Labels   = 2
};

struct mask
{
    const char *alias{};
    bool hide_state{};

    const char *nameOr(const char *original) const
    {
        return alias ? alias : original;
    }

    // Work on the formatted HUD copy only. Never use player text as a format
    // string. A missing or transformed sender must not expose the original line.
    void maskSender(std::string &line, std::string_view sender) const
    {
        if (!alias)
            return;
        const auto pos = sender.empty() ? std::string::npos : line.find(sender);
        if (pos != std::string::npos)
            line.replace(pos, sender.size(), alias);
        else if (line.find(alias) == std::string::npos)
            line = std::string(alias) + ": [message hidden]";
    }
};

class Aliases
{
public:
    mask lookup(int level, Style style, Relation relation, unsigned account, int user_id = 0)
    {
        if (level <= 0 || level < static_cast<int>(relation))
            return {};

        const bool neutral = style == Style::Neutral;
        if (neutral || relation == Relation::Unknown)
            relation = Relation::Player;
        if (relation == Relation::Local)
            return { "Local" };

        constexpr std::array LABELS{ "Friend", "Party", "Player" };
        const auto index = static_cast<int>(relation) - static_cast<int>(Relation::Friend);
        if (style == Style::Labels || (!account && user_id <= 0))
            return { LABELS[index], neutral };

        // A server user ID is only a fallback for players without an account.
        // Separate the key spaces, and never print either ID in an alias.
        const std::int64_t key = account ? std::int64_t(account) : -std::int64_t(user_id);
        std::lock_guard lock(mutex);
        const auto number = numbers.try_emplace(key, numbers.size()).first->second;
        if (number == labels.size())
        {
            const auto suffix = " " + std::to_string(number + 1);
            labels.push_back({ LABELS[0] + suffix, LABELS[1] + suffix, LABELS[2] + suffix });
        }
        return { labels[number][index].c_str(), neutral };
    }

    void reset()
    {
        std::lock_guard lock(mutex);
        numbers.clear();
    }

private:
    std::mutex mutex;
    std::unordered_map<std::int64_t, std::size_t> numbers;
    // Only generated text survives a reset. Deque growth keeps returned C
    // strings valid across lookups, including both names in a single message.
    std::deque<std::array<std::string, 3>> labels;
};

bool enabled();
bool hideChat();
mask forPlayer(unsigned account, int user_id = 0);
const char *displayName(const player_info_s &info);
} // namespace streamer
