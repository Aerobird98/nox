# Method calls on long-lived objects: a counter and a toggle called in a
# hot loop, as classes.
class Counter:
    def __init__(self):
        self.count = 0

    def add(self, n):
        self.count += n
        return self

    def get(self):
        return self.count


class Toggle:
    def __init__(self, state):
        self.state = state

    def flip(self):
        self.state = not self.state
        return self

    def value(self):
        return self.state


counter = Counter()
toggle = Toggle(True)
on = 0
i = 0
while i < 1000000:
    counter.add(i).add(1)
    if toggle.flip().value():
        on += 1
    i += 1
print(counter.get(), on)
