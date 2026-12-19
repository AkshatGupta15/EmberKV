#pragma once
// Turns one line of text from a client into a call on the store, and returns
// the reply as text. Example: "SET name Ada" -> "OK".
#include "store.hpp"

#include <string>
#include <vector>

// Splits a line into words. Text inside "double quotes" stays one word,
// so  SET user "Ada Lovelace"  gives  [SET] [user] [Ada Lovelace].
std::vector<std::string> splitWords(const std::string& line);

std::string toUpper(std::string text);

std::string handleCommand(Store& store, const std::string& line);
