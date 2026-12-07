"""plot_results.py - draw charts from results/*.csv (needs matplotlib).

Usage: python3 plot_results.py
Writes results/scaling.png (query time vs records) and results/opt_levels.png.
"""
import csv
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


def read(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


rows = read("results/benchmark_thr30000.csv")
n = [int(r["records"]) / 1e6 for r in rows]
base = [float(r["baseline_ms"]) for r in rows]
opt = [float(r["optimized_ms"]) for r in rows]

fig, ax = plt.subplots(figsize=(6.5, 4))
ax.plot(n, base, "o-", color="#c0392b", label="baseline")
ax.plot(n, opt, "o-", color="#1f6f8b", label="optimized")
for x, b, o in zip(n, base, opt):
    ax.annotate(f"{b / o:.1f}x", (x, o), textcoords="offset points", xytext=(0, 8), ha="center", fontsize=8)
ax.set_xlabel("records (millions)")
ax.set_ylabel("query time (ms, median)")
ax.set_title("Query time vs input size")
ax.legend()
ax.grid(alpha=0.3)
fig.tight_layout()
fig.savefig("results/scaling.png", dpi=160)

levels = read("results/opt_levels.csv")
x = range(len(levels))
fig, ax = plt.subplots(figsize=(6.5, 4))
w = 0.38
ax.bar([i - w / 2 for i in x], [float(r["baseline_ms"]) for r in levels], w, color="#c0392b", label="baseline")
ax.bar([i + w / 2 for i in x], [float(r["optimized_ms"]) for r in levels], w, color="#1f6f8b", label="optimized")
ax.set_xticks(list(x))
ax.set_xticklabels([r["level"] for r in levels])
ax.set_ylabel("query time (ms, median)")
ax.set_title("Query time by compiler optimization level")
ax.legend()
ax.grid(axis="y", alpha=0.3)
fig.tight_layout()
fig.savefig("results/opt_levels.png", dpi=160)
print("wrote results/scaling.png and results/opt_levels.png")
