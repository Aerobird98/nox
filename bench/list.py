items = []
i = 0
while i < 300000:
    items.append((i * 7919) % 100003)
    i += 1
total = 0
for r in range(5):
    for x in items: total += x
items.sort()
print(total, items[0], items[-1])
