parts = []
i = 0
while i < 100000:
    parts.append(str(i))
    i += 1
joined = ",".join(parts)
back = joined.split(",")
s = ""
i = 0
while i < 20000:
    s += "x"
    i += 1
print(len(joined), len(back), len(s))
