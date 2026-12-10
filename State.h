#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

// FNV-1a, to recognise a ROM and to notice a damaged file
inline uint32_t fnv1a(const uint8_t* data, size_t size)
{
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; i++)
        hash = (hash ^ data[i]) * 16777619u;
    return hash;
}

// Writes or reads a save state. Every part of the console has one serialize(StateStream&) that lists
// its members, so saving and loading can't get out of step.
class StateStream
{
public:
    explicit StateStream(std::vector<uint8_t>& out) : m_out(&out) {}                        // save
    StateStream(const uint8_t* data, size_t size) : m_in(data), m_left(size) {}             // load

    template <class... T>
    void operator()(T&... values) { (item(values), ...); }

    void bytes(void* data, size_t size)
    {
        if (m_out)
        {
            const uint8_t* p = static_cast<const uint8_t*>(data);
            m_out->insert(m_out->end(), p, p + size);
        }
        else if (size <= m_left)
        {
            std::memcpy(data, m_in, size);
            m_in += size;
            m_left -= size;
        }
    }

private:
    template <class T>
    void item(T& value)
    {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>, "serialize its members instead");
        bytes(&value, sizeof(value));
    }
    // memory whose size the ROM decides: the size itself isn't stored
    void item(std::vector<uint8_t>& memory) { bytes(memory.data(), memory.size()); }

    std::vector<uint8_t>* m_out = nullptr;
    const uint8_t* m_in = nullptr;
    size_t m_left = 0;
};
