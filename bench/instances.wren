// Short-lived objects with methods: every step makes two vectors and calls
// their methods, as a class.
class Vector {
  construct new(x, y) {
    _x = x
    _y = y
  }
  x { _x }
  y { _y }
  plus(other) { Vector.new(_x + other.x, _y + other.y) }
  dot(other) { _x * other.x + _y * other.y }
  scale(k) {
    _x = _x * k
    _y = _y * k
    return this
  }
}

var sum = 0
var unit = Vector.new(1, 1)
var i = 0
while (i < 300000) {
  var v = Vector.new(i, 1).plus(unit).scale(2)
  sum = sum + v.dot(unit)
  i = i + 1
}
System.print(sum)
