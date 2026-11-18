#pragma once
#include <cstddef>
#include <cstdint>

enum IPType { IPv4, IPv6 };
class IPAddress {
public:
    explicit IPAddress(uint32_t address = 0, IPType type = IPv4) : address_(address), type_(type) {}
    IPType type() const { return type_; }
    explicit operator uint32_t() const { return address_; }
private:
    uint32_t address_;
    IPType type_;
};
uint32_t millis();
void delay(uint32_t milliseconds);
