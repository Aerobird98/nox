var m = {}
var i = 0
while (i < 200000) {
  m["k%(i % 5000)"] = i
  i = i + 1
}
var hits = 0
i = 0
while (i < 200000) {
  if (m["k%(i % 7000)"] != null) hits = hits + 1
  i = i + 1
}
var sum = 0
for (v in m.values) sum = sum + v
System.print("%(hits) %(sum)")
