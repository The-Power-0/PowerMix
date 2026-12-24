#pragma once
#include <string>
namespace pm {
std::string ping_lan(const std::string& peer);
void listen_lan(const std::string& local,int seconds);
}
