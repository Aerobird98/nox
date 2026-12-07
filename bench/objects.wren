var point = Fn.new {|x, y|
  return {"x": x, "y": y}
}
var acc = point.call(0, 0)
var i = 0
while (i < 300000) {
  var p = point.call(i, i * 2)
  acc["x"] = acc["x"] + p["x"]
  acc["y"] = acc["y"] + p["y"]
  i = i + 1
}
var x = acc["x"]
var y = acc["y"]
System.print("%(x) %(y)")
