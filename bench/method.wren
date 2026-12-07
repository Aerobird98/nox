// Method calls on long-lived objects: a counter and a toggle called in a
// hot loop, as classes.
class Counter {
  construct new() { _count = 0 }
  add(n) {
    _count = _count + n
    return this
  }
  get { _count }
}

class Toggle {
  construct new(state) { _state = state }
  flip() {
    _state = !_state
    return this
  }
  value { _state }
}

var counter = Counter.new()
var toggle = Toggle.new(true)
var on = 0
var i = 0
while (i < 1000000) {
  counter.add(i).add(1)
  if (toggle.flip().value) on = on + 1
  i = i + 1
}
System.print("%(counter.get) %(on)")
