var items = []
var i = 0
while (i < 300000) {
  items.add((i * 7919) % 100003)
  i = i + 1
}
var total = 0
for (round in 1..5) {
  for (x in items) total = total + x
}
items.sort()
System.print("%(total) %(items[0]) %(items[-1])")
