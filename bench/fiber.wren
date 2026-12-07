var range = Fn.new {|n|
  return Fiber.new {
    var i = 0
    while (i < n) {
      Fiber.yield(i)
      i = i + 1
    }
  }
}
var total = 0
var numbers = range.call(1000000)
while (true) {
  var x = numbers.call()
  if (numbers.isDone) break
  total = total + x
}
System.print(total)
