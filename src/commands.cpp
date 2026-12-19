#include "commands.hpp"

#include <cctype>

std::vector<std::string> splitWords(const std::string& line) {
    std::vector<std::string> words;
    std::string word;
    bool inQuotes = false;
    bool haveWord = false;  // lets "" count as an (empty) word

    for (char c : line) {
        if (c == '"') {
            inQuotes = !inQuotes;
            haveWord = true;
        } else if (c == ' ' && !inQuotes) {
            if (haveWord) words.push_back(word);
            word.clear();
            haveWord = false;
        } else {
            word += c;
            haveWord = true;
        }
    }
    if (haveWord) words.push_back(word);
    return words;
}

std::string toUpper(std::string text) {
    for (char& c : text) c = (char)std::toupper((unsigned char)c);
    return text;
}

namespace {
// Reads a whole number. Returns false for things like "abc" or "12x".
bool toNumber(const std::string& text, long long& number) {
    try {
        size_t used = 0;
        number = std::stoll(text, &used);
        return used == text.size();
    } catch (...) {
        return false;
    }
}
std::string integer(long long n) { return "(integer) " + std::to_string(n); }
}  // namespace

std::string handleCommand(Store& store, const std::string& line) {
    std::vector<std::string> words = splitWords(line);
    if (words.empty()) return "ERR empty command";

    std::string command = toUpper(words[0]);
    size_t count = words.size();

    // Keys go into the log as one word, so they can't be empty or contain spaces.
    if (count >= 2 && (words[1].empty() || words[1].find(' ') != std::string::npos))
        return "ERR key must be one word";

    if (command == "PING") return "PONG";

    if (command == "SET") {
        if (count == 3) {
            store.set(words[1], words[2]);
            return "OK";
        }
        if (count == 5 && toUpper(words[3]) == "EX") {
            long long seconds;
            if (!toNumber(words[4], seconds) || seconds <= 0) return "ERR expire time must be a positive number";
            store.set(words[1], words[2], seconds * 1000);
            return "OK";
        }
        return "ERR usage: SET key value [EX seconds]";
    }

    if (command == "GET") {
        if (count != 2) return "ERR usage: GET key";
        std::string value;
        if (store.get(words[1], value)) return value;
        return "(nil)";
    }

    if (command == "DEL") {
        if (count != 2) return "ERR usage: DEL key";
        return integer(store.del(words[1]) ? 1 : 0);
    }

    if (command == "EXPIRE") {
        if (count != 3) return "ERR usage: EXPIRE key seconds";
        long long seconds;
        if (!toNumber(words[2], seconds)) return "ERR seconds must be a number";
        return integer(store.expire(words[1], seconds * 1000) ? 1 : 0);
    }

    if (command == "TTL") {
        if (count != 2) return "ERR usage: TTL key";
        long long ms = store.ttl(words[1]);
        if (ms < 0) return integer(ms);  // -1 no expiry, -2 missing
        return integer((ms + 999) / 1000);  // round up to whole seconds
    }

    if (command == "DBSIZE") return integer(store.size());

    if (command == "STATS") {
        return "hits:" + std::to_string(store.hits) + " misses:" + std::to_string(store.misses) +
               " evictions:" + std::to_string(store.evictions) + " keys:" + std::to_string(store.size());
    }

    return "ERR unknown command '" + words[0] + "'";
}
