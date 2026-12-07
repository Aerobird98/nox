var parts = []
var i = 0
while (i < 100000) {
  parts.add(i.toString)
  i = i + 1
}
var joined = parts.join(",")
var back = joined.split(",")
var s = ""
i = 0
while (i < 20000) {
  s = s + "x"
  i = i + 1
}
System.print("%(joined.bytes.count) %(back.count) %(s.bytes.count)")
