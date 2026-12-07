var sum = 0
var i = 0
while (i < 3000) {
  var j = 0
  while (j < 1000) {
    sum = sum + (i * j) % 7
    j = j + 1
  }
  i = i + 1
}
System.print(sum)
