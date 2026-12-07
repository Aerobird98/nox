def rng(n):
    i = 0
    while i < n:
        yield i
        i += 1
total = 0
for x in rng(1000000): total += x
print(total)
