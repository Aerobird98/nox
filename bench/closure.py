def counter():
    n = 0
    def inc():
        nonlocal n
        n += 1
        return n
    return inc
total = 0
i = 0
while i < 2000:
    c = counter()
    j = 0
    while j < 500:
        total += c()
        j += 1
    i += 1
print(total)
