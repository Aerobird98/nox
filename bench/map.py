m = {}
i = 0
while i < 200000:
    m["k" + str(i % 5000)] = i
    i += 1
hits = 0
i = 0
while i < 200000:
    if m.get("k" + str(i % 7000)) is not None: hits += 1
    i += 1
s = 0
for k, v in m.items(): s += v
print(hits, s)
