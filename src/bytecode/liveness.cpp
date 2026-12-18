#include "liveness.hpp"

#include <limits>
#include <new>

namespace svm::bytecode {
namespace {

// Bound the cost of this optional optimization for very large bytecode files.
constexpr std::size_t map_budget = 64 * 1024 * 1024;
constexpr std::size_t scratch_budget = 64 * 1024 * 1024;
constexpr std::size_t work_limit = 64 * 1024 * 1024;
constexpr std::size_t no_map = std::numeric_limits<std::size_t>::max();

struct Predecessor {
    std::size_t instruction;
    bool exceptional;
};

bool within_scratch_budget(const Function& function) {
    // At most three incoming edges per instruction on average. Account for
    // vector capacity growth, the worklist, visited tags, use lists and site indices.
    constexpr auto per_instruction = sizeof(std::vector<Predecessor>)
        + 6 * sizeof(Predecessor) + 6 * sizeof(std::size_t);
    const auto local_lists = function.local_count * sizeof(std::vector<std::size_t>);
    return local_lists < scratch_budget
        && function.code.size() <= (scratch_budget - local_lists) / per_instruction;
}

bool needs_root_map(Opcode opcode) {
    switch (opcode) {
        case Opcode::Call:
        case Opcode::Invoke:
        case Opcode::Alloc:
        case Opcode::AllocTypedArray:
        case Opcode::New:
            return true;
        default:
            return false;
    }
}

bool overwrites_local(const Instruction& instruction, std::size_t slot) {
    return (instruction.opcode == Opcode::Store || instruction.opcode == Opcode::ClearLocal)
        && std::cmp_equal(instruction.operand, slot);
}

bool can_dispatch_exception(Opcode opcode) {
    // These operations neither allocate nor raise a catchable VM fault for valid code.
    // All other operations can conservatively be treated as potentially throwing.
    switch (opcode) {
        case Opcode::ClearLocal:
        case Opcode::Jmp:
        case Opcode::Halt:
            return false;
        default:
            return true;
    }
}

using Predecessors = std::vector<std::vector<Predecessor>>;

Predecessors build_predecessors(const Function& function) {
    const auto& code = function.code;
    Predecessors predecessors(code.size());
    for (std::size_t pc = 0; pc < code.size(); ++pc) {
        const auto& instruction = code[pc];
        const auto add = [&](std::size_t target, bool exceptional = false) {
            predecessors.at(target).push_back({pc, exceptional});
        };
        switch (instruction.opcode) {
            case Opcode::Jmp:
            case Opcode::Jz:
            case Opcode::Read:
                add(static_cast<std::size_t>(instruction.operand));
                break;
            default:
                break;
        }
        if (pc + 1 < code.size() && instruction.opcode != Opcode::Jmp
            && instruction.opcode != Opcode::Ret && instruction.opcode != Opcode::Halt
            && instruction.opcode != Opcode::Throw) {
            add(pc + 1);
        }
        // The loader has already resolved and validated the enclosing try scope.
        // An exception observes the state before a possible local write.
        if (instruction.scope && can_dispatch_exception(instruction.opcode)) {
            add(static_cast<std::size_t>(code.at(*instruction.scope).operand), true);
        }
    }
    return predecessors;
}

std::vector<LocalRootMap> analyze(const Function& function, std::size_t& remaining_bytes) {
    const auto& code = function.code;
    constexpr auto max_mapped_locals = std::size_t{std::numeric_limits<std::uint16_t>::max()} + 1;
    if (function.local_count == 0 || function.local_count > max_mapped_locals
        || remaining_bytes == 0) {
        return {};
    }

    std::size_t site_count = 0;
    bool has_loads = false;
    for (const auto& instruction : code) {
        if (needs_root_map(instruction.opcode)) {
            ++site_count;
        }
        has_loads = has_loads || instruction.opcode == Opcode::Load;
    }
    if (site_count == 0 || site_count > remaining_bytes / sizeof(LocalRootMap)
        || (has_loads && !within_scratch_budget(function))) {
        return {};
    }

    std::vector<LocalRootMap> roots;
    roots.reserve(site_count);
    if (!has_loads) {
        // No local is ever read. Empty maps exclude every local root without a graph traversal.
        const auto bytes = roots.capacity() * sizeof(LocalRootMap);
        if (bytes > remaining_bytes) {
            return {};
        }
        for (std::size_t pc = 0; pc < code.size(); ++pc) {
            if (needs_root_map(code[pc].opcode)) {
                roots.push_back({pc, {}});
            }
        }
        remaining_bytes -= bytes;
        return roots;
    }
    std::vector<std::size_t> site_indices(code.size(), no_map);
    std::vector<std::vector<std::size_t>> uses(function.local_count);
    for (std::size_t pc = 0; pc < code.size(); ++pc) {
        if (needs_root_map(code[pc].opcode)) {
            site_indices[pc] = roots.size();
            roots.push_back({pc, {}});
        }
        if (code[pc].opcode == Opcode::Load) {
            uses.at(static_cast<std::size_t>(code[pc].operand)).push_back(pc);
        }
    }
    std::size_t bytes = roots.capacity() * sizeof(LocalRootMap);
    if (bytes > remaining_bytes) {
        return {};
    }

    const auto predecessors = build_predecessors(function);
    // Each slot is visited independently. Marking by slot number avoids clearing a
    // per-instruction bitmap every time and avoids a dense instructions x locals matrix.
    std::vector<std::size_t> visited(code.size(), 0);
    std::vector<std::size_t> pending;
    std::size_t work = 0;
    for (std::size_t slot = 0; slot < uses.size(); ++slot) {
        const auto enqueue = [&](std::size_t pc) {
            if (visited[pc] != slot + 1) {
                visited[pc] = slot + 1;
                pending.push_back(pc);
            }
        };
        for (const auto pc : uses[slot]) {
            enqueue(pc);
        }
        while (!pending.empty()) {
            const auto pc = pending.back();
            pending.pop_back();
            if (++work > work_limit) {
                return {};
            }
            if (site_indices[pc] != no_map) {
                auto& locals = roots[site_indices[pc]].locals;
                const auto old_capacity = locals.capacity();
                locals.push_back(static_cast<std::uint16_t>(slot));
                bytes += (locals.capacity() - old_capacity) * sizeof(std::uint16_t);
                if (bytes > remaining_bytes) {
                    return {};
                }
            }
            for (const auto& edge : predecessors[pc]) {
                if (++work > work_limit) {
                    return {};
                }
                // A normal store kills the previous value. A handler can still
                // observe it when the operation fails before completing the store.
                if (edge.exceptional || !overwrites_local(code[edge.instruction], slot)) {
                    enqueue(edge.instruction);
                }
            }
        }
    }
    remaining_bytes -= bytes;
    return roots;
}

}  // namespace

void analyze_local_liveness(std::span<Function> functions) {
    std::size_t remaining_bytes = map_budget;
    for (auto& function : functions) {
        try {
            function.local_roots = analyze(function, remaining_bytes);
        } catch (const std::bad_alloc&) {
            // The interpreter can always scan all locals when no map is available.
            function.local_roots.clear();
        }
    }
}

}  // namespace svm::bytecode
