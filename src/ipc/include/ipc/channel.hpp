#pragma once
#include "ipc/handle.hpp"
#include "ipc/shared_word.hpp"
#include <type_traits>

namespace vstmic {
struct Block {
    static constexpr unsigned limit = 2048;
    unsigned frames;
    Counter latency;
    Counter editor;
    float input[limit * 2];
    float output[limit * 2];
    Counter stateWarning;
    Counter latencyRevision;
    Counter parameterRevision;
    Counter editorBusy;
    Counter editorActivity;
};
static_assert(std::is_standard_layout_v<Block> && std::is_trivially_destructible_v<Block>);
static_assert(sizeof(Block) == (8 + 4 * Block::limit) * sizeof(LONG));

struct Channel {
    Handle mapping, request, ready;
    Block* block;

    Channel(const std::wstring& name, bool owner)
        : mapping(owner ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                            0, sizeof(Block), name.c_str())
                        : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
          request(owner ? CreateEventW(nullptr, FALSE, FALSE, (name + L"-in").c_str())
                        : OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, (name + L"-in").c_str())),
          ready(owner ? CreateEventW(nullptr, FALSE, FALSE, (name + L"-out").c_str())
                      : OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, (name + L"-out").c_str())),
          block(static_cast<Block*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)))) {
        if (!block) throw std::runtime_error("Cannot map audio buffer");
    }
    ~Channel() { UnmapViewOfFile(block); }
};
}
