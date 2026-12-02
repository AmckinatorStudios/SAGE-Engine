#!/usr/bin/env python3
"""Check module layers and SCC cycles against an exact include baseline.

Tracks both directions of every edge inside a strongly connected component,
including cycles longer than two modules and cycles across layers. Baseline
identities are source file + resolved header + reason, never aggregate counts.
--update can only remove debt; adding debt requires an explicit reviewed edit.
Forwarding headers are followed to their destinations, not an escape hatch.
This is a lexical include graph (all #if branches), not compiler preprocessing.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
BASELINE = ROOT / "scripts/layer_baseline.json"

# Снизу вверх. Каждый модуль engine/src/sage/* обязан быть в одном из слоёв —
# новый модуль без слоя тоже провал: иначе он оказался бы вне правил.
LAYERS = [
    ("основа", ["rhi", "core"]),
    ("службы", ["events", "vars", "input", "physics", "ai"]),
    ("ресурсы", ["assets"]),
    ("мир", ["render", "ecs", "scene", "anim", "audio", "gi", "ui", "net"]),
    ("язык", ["lang"]),
    ("скрипты", ["scripting"]),
    ("программа", ["app"]),
]

# Реализации вне engine/src/sage: каталог -> слой. physics — мост физики со
# сценой (PhysicsScene читает компоненты сцены, меши и ассеты), поэтому «мир»,
# а не «службы»: в службах лежит только интерфейс sage/physics.
IMPLS = {"physics": "мир", "rhi": "основа"}
IMPL_USERS = {"app"}  # кому из модулей sage можно включать заголовки реализаций


INCLUDE = re.compile(r'^\s*#\s*include\s*["<]([^">]+)[">]', re.MULTILINE)
COMMENTS = re.compile(r'/\*.*?\*/|//[^\n]*', re.DOTALL)
EXTENSIONS = {".h", ".hpp", ".cpp", ".inl"}


def strongly_connected(graph):
    """Tarjan SCC, with deterministic output for diagnostics and tests."""
    indices, low, stack, active, result = {}, {}, [], set(), []

    def visit(node):
        indices[node] = low[node] = len(indices)
        stack.append(node)
        active.add(node)
        for target in sorted(graph.get(node, ())):
            if target not in indices:
                visit(target)
                low[node] = min(low[node], low[target])
            elif target in active:
                low[node] = min(low[node], indices[target])
        if low[node] == indices[node]:
            component = []
            while True:
                member = stack.pop()
                active.remove(member)
                component.append(member)
                if member == node:
                    break
            result.append(tuple(sorted(component)))

    for node in sorted(graph):
        if node not in indices:
            visit(node)
    return sorted(result)


def scan(root=ROOT):
    src = Path(root) / "engine/src"
    level = {module: i for i, (_, modules) in enumerate(LAYERS) for module in modules}
    names = [name for name, _ in LAYERS]
    for directory, layer in IMPLS.items():
        level[directory + "(реализация)"] = names.index(layer)
    unknown = sorted(p.name for p in (src / "sage").iterdir()
                     if p.is_dir() and p.name not in level)
    texts = {p.resolve(): p.read_text(encoding="utf-8")
             for top in [src / "sage", *(src / d for d in IMPLS)]
             for p in sorted(top.rglob("*")) if p.suffix in EXTENSIONS}

    def owner(path):
        parts = path.relative_to(src.resolve()).parts
        return parts[1] if parts[0] == "sage" else parts[0] + "(реализация)"

    def resolve(path, include):
        for candidate in (path.parent / include, src / include):
            candidate = candidate.resolve()
            if candidate in texts:
                return candidate
        return None

    forwards = {path for path, text in texts.items() if "SAGE_FORWARD_HEADER" in text}
    for path in sorted(forwards):
        code = COMMENTS.sub("", texts[path])
        body = INCLUDE.sub("", code)
        body = re.sub(r'^\s*#\s*pragma\s+once\s*$', "", body, flags=re.MULTILINE)
        if path.suffix not in {".h", ".hpp", ".inl"} or body.strip() or len(INCLUDE.findall(code)) != 1:
            raise ValueError("forwarding header must contain only pragma once and one include: " + str(path))

    def destinations(path, visited=frozenset()):
        if path in visited:
            raise ValueError("forwarding header cycle: " + str(path))
        if "SAGE_FORWARD_HEADER" not in texts[path]:
            return {path}
        targets = set()
        for include in INCLUDE.findall(COMMENTS.sub("", texts[path])):
            target = resolve(path, include)
            if target:
                targets.update(destinations(target, visited | {path}))
        if not targets:
            raise ValueError("forwarding header has no engine destination: " + str(path))
        return targets

    for path in sorted(forwards):
        destinations(path)  # validate even unreferenced bridges
    graph, includes = {}, []
    for path, text in texts.items():
        if "SAGE_FORWARD_HEADER" in text:
            continue
        module = owner(path)
        if module not in level:
            continue
        graph.setdefault(module, set())
        for include in INCLUDE.findall(COMMENTS.sub("", text)):
            target = resolve(path, include)
            if not target:
                continue
            for target in sorted(destinations(target)):
                dest = owner(target)
                if dest == module or dest not in level:
                    continue
                graph[module].add(dest)
                includes.append((module, dest, path.relative_to(Path(root).resolve()).as_posix(),
                                 target.relative_to(Path(root).resolve()).as_posix()))
    cycles = [scc for scc in strongly_connected(graph) if len(scc) > 1]
    membership = {module: i for i, scc in enumerate(cycles) for module in scc}
    debt = Counter()
    for module, dest, source, target in includes:
        reasons = []
        if level[dest] > level[module]:
            reasons.append("upward")
        if dest.endswith("(реализация)") and not module.endswith("(реализация)") and module not in IMPL_USERS:
            reasons.append("implementation")
        if module in membership and membership.get(dest) == membership[module]:
            reasons.append("cycle")
        for reason in reasons:
            debt[f"{reason}: {source} -> {target}"] += 1
    return unknown, dict(sorted(debt.items())), cycles


def compare(current, baseline):
    added = {key: n for key, n in current.items() if n > baseline.get(key, 0)}
    removed = {key: n for key, n in baseline.items() if n > current.get(key, 0)}
    return added, removed


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--update", action="store_true", help="prune resolved debt only")
    args = parser.parse_args(argv)
    try:
        unknown, debt, cycles = scan()
    except ValueError as error:
        print("INVALID INCLUDE GRAPH: " + str(error))
        return 1
    baseline = json.loads(BASELINE.read_text(encoding="utf-8"))
    if baseline.get("version") != 2:
        print("Exact baseline v2 required; aggregate counts cannot authorize dependencies.")
        return 1
    added, removed = compare(debt, baseline["includes"])
    for scc in cycles:
        print("SCC: " + ", ".join(scc))
    for module in unknown:
        print("MODULE WITHOUT LAYER: " + module)
    for key, count in added.items():
        print(f"NEW DEPENDENCY: {key} ({count}, baseline {baseline['includes'].get(key, 0)})")
    if unknown or added:
        return 1
    if args.update:
        BASELINE.write_text(json.dumps({"version": 2, "includes": debt}, ensure_ascii=False, indent=2) + "\n",
                            encoding="utf-8")
    elif removed:
        print("Resolved debt; run python scripts/check_layers.py --update:")
        for key in removed:
            print("  " + key)
        return 1
    print(f"Layers checked: {len(debt)} exact include records, {len(cycles)} SCCs")
    return 0


if __name__ == "__main__":
    sys.exit(main())
