var counter = Fn.new {
  var n = 0
  return Fn.new {
    n = n + 1
    return n
  }
}
var total = 0
var i = 0
while (i < 2000) {
  var c = counter.call()
  var j = 0
  while (j < 500) {
    total = total + c.call()
    j = j + 1
  }
  i = i + 1
}
System.print(total)
