#include "liveness.hpp"
#include "format.hpp"

#include <limits>
#include <new>

namespace svm::bytecode {
namespace {

// Bound the cost of building root maps while linking.
constexpr std::size_t map_budget = 64 * 1024 * 1024;
constexpr std::size_t scratch_budget = 64 * 1024 * 1024;
constexpr std::size_t work_limit = 64 * 1024 * 1024;
constexpr std::size_t no_map = std::numeric_limits<std::size_t>::max();

struct Predecessor {
    std::size_t instruction;
    bool exceptional;
};

std::optional<std::size_t> exceptional_edge_budget(const Function& function) {
    // Account for normal edges, the worklist, visited tags, use lists and site indices.
    // Exceptional edges have a separate budget because multiple filters can be skipped.
    constexpr auto per_instruction = sizeof(std::vector<Predecessor>)
        + 6 * sizeof(Predecessor) + 6 * sizeof(std::size_t);
    const auto local_lists = function.local_count * sizeof(std::vector<std::size_t>);
    if (local_lists >= scratch_budget || function.code.size() > (scratch_budget - local_lists) / per_instruction) {
        return std::nullopt;
    }
    const auto remaining = scratch_budget - local_lists - function.code.size() * per_instruction;
    return remaining / (2 * sizeof(Predecessor));
}

bool needs_root_map(Opcode opcode) {
    return instruction_spec(opcode)->safepoint;
}

bool overwrites_local(const Instruction& instruction, std::size_t slot) {
    return instruction.opcode == Opcode::Store
        && std::cmp_equal(instruction.operand, slot);
}

using Predecessors = std::vector<std::vector<Predecessor>>;

Predecessors build_predecessors(const Function& function, std::size_t edge_limit) {
    const auto& code = function.code;
    Predecessors predecessors(code.size());
    std::size_t exceptional_edges = 0;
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
        if (pc + 1 < code.size() && instruction_spec(instruction.opcode)->falls_through) {
            add(pc + 1);
        }
        // The loader has already resolved and validated the enclosing try scope.
        // An exception observes the state before a possible local write.
        if (instruction_spec(instruction.opcode)->may_throw) {
            for (auto scope = instruction.scope; scope; scope = code.at(*scope).scope) {
                if (++exceptional_edges > edge_limit) {
                    throw std::runtime_error("exceptional edge budget exceeded in '" + function.name + "'");
                }
                const auto& handler = code.at(*scope);
                add(static_cast<std::size_t>(handler.operand), true);
                if (handler.exception_filter.kind == ExceptionKind::Any) {
                    break;
                }
            }
        }
    }
    return predecessors;
}

std::vector<LocalRootMap> analyze(const Function& function, std::size_t& remaining_bytes) {
    const auto& code = function.code;
    if (function.local_count == 0) {
        return {};
    }
    if (function.local_count - 1 > std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("too many locals for root maps in '" + function.name + "'");
    }

    std::size_t site_count = 0;
    bool has_loads = false;
    for (const auto& instruction : code) {
        if (needs_root_map(instruction.opcode)) {
            ++site_count;
        }
        has_loads = has_loads || instruction.opcode == Opcode::Load;
    }
    if (site_count == 0) {
        return {};
    }
    const auto edge_budget = exceptional_edge_budget(function);
    if (has_loads && !edge_budget) {
        throw std::runtime_error("local liveness scratch limit exceeded in '" + function.name + "'");
    }

    const auto charge = [&](std::size_t count, std::size_t size) {
        if (count > remaining_bytes / size) {
            throw std::runtime_error("local root map limit exceeded in '" + function.name + "'");
        }
        remaining_bytes -= count * size;
    };
    charge(site_count, sizeof(LocalRootMap));
    std::vector<LocalRootMap> roots;
    roots.reserve(site_count);
    charge(roots.capacity() - site_count, sizeof(LocalRootMap));
    for (std::size_t pc = 0; pc < code.size(); ++pc) {
        if (needs_root_map(code[pc].opcode)) {
            roots.push_back({pc, {}});
        }
    }
    if (!has_loads) {
        return roots;
    }

    std::vector<std::size_t> site_indices(code.size(), no_map);
    for (std::size_t i = 0; i < roots.size(); ++i) {
        site_indices[roots[i].instruction] = i;
    }
    std::vector<std::vector<std::size_t>> uses(function.local_count);
    for (std::size_t pc = 0; pc < code.size(); ++pc) {
        if (code[pc].opcode == Opcode::Load) {
            uses.at(static_cast<std::size_t>(code[pc].operand)).push_back(pc);
        }
    }
    const auto predecessors = build_predecessors(function, *edge_budget);
    // Each slot is visited independently. Marking by slot number avoids clearing a
    // per-instruction bitmap every time and avoids a dense instructions x locals matrix.
    std::vector<std::size_t> visited(code.size(), 0);
    std::vector<std::size_t> pending;
    std::size_t work = 0;
    const auto check_work = [&] {
        if (++work > work_limit) {
            throw std::runtime_error("local liveness work limit exceeded in '" + function.name + "'");
        }
    };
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
            check_work();
            if (site_indices[pc] != no_map) {
                auto& locals = roots[site_indices[pc]].locals;
                const auto old_capacity = locals.capacity();
                locals.push_back(static_cast<std::uint16_t>(slot));
                charge(locals.capacity() - old_capacity, sizeof(std::uint16_t));
            }
            for (const auto& edge : predecessors[pc]) {
                check_work();
                // A normal store kills the previous value. A handler can still
                // observe it when the operation fails before completing the store.
                if (edge.exceptional || !overwrites_local(code[edge.instruction], slot)) {
                    enqueue(edge.instruction);
                }
            }
        }
    }
    return roots;
}

}  // namespace

void analyze_local_liveness(std::span<Function> functions) {
    std::size_t remaining_bytes = map_budget;
    for (auto& function : functions) {
        try {
            function.local_roots = analyze(function, remaining_bytes);
        } catch (const std::bad_alloc&) {
            throw std::runtime_error("out of memory building local root maps for '" + function.name + "'");
        }
    }
}

}  // namespace svm::bytecode
