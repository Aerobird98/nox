# Short-lived objects with methods: every step makes two vectors and calls
# their methods, as a class.
class Vector:
    def __init__(self, x, y):
        self.x = x
        self.y = y

    def plus(self, other):
        return Vector(self.x + other.x, self.y + other.y)

    def dot(self, other):
        return self.x * other.x + self.y * other.y

    def scale(self, k):
        self.x *= k
        self.y *= k
        return self


total = 0
unit = Vector(1, 1)
i = 0
while i < 300000:
    v = Vector(i, 1).plus(unit).scale(2)
    total += v.dot(unit)
    i += 1
print(total)
