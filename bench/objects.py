def point(x, y): return {"x": x, "y": y}
acc = point(0, 0)
i = 0
while i < 300000:
    p = point(i, i * 2)
    acc["x"] += p["x"]
    acc["y"] += p["y"]
    i += 1
print(acc["x"], acc["y"])
