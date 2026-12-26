#pragma once
#include <string>
#include <vector>
namespace pm {
struct Endpoint { std::wstring id; std::string name, direction, roles; bool capture{}; std::string adapter, description; };
std::vector<Endpoint> endpoints();
std::string scan_audio(const std::vector<Endpoint>& list);
std::string probe_audio(const Endpoint& ep,int seconds);
}

namespace pm { bool brand_virtual_endpoints(); }
