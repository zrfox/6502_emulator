#pragma once
#include <memory>

#include "Cartridge.h"

// The cartridge hardware for an iNES mapper number, without any memory in it yet. nullptr if the mapper
// is not supported. `chrRomSize` tells boards apart that share a number.
std::unique_ptr<Cartridge> createMapper(int number, size_t chrRomSize);
