#include "preferred_account.hpp"
#include <cassert>
#include <set>
int main() {
    using eosio::interop::available_preferred_account;
    std::set<std::string> occupied;
    auto exists = [&](const std::string& name) { return occupied.count(name) != 0; };
    assert(available_preferred_account("hellotoworld", exists).value() == "hellotoworld");
    occupied.insert("hellotoworld");
    assert(!available_preferred_account("hellotoworld", exists)); // submit-time race
    for (const auto& value : {"", "short", "other.suffix", "Uppercase123", "invalid00000", "toolong123451"})
        assert(!available_preferred_account(value, exists));
    assert(available_preferred_account("abcde1234512", exists));
}
