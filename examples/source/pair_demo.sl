class Pair<A, B> {
    field first: A;
    field second: B;

    constructor(first: A, second: B) {
        this.first = first;
        this.second = second;
    }

    fn left() -> A { return this.first; }
    fn right() -> B { return this.second; }
}

class Item {
    field value: int;
    constructor(value: int) { this.value = value; }
}

fn main() {
    let pair = new Pair<int, Item>(10, new Item(20));
    let reversed = new Pair<Item, int>(new Item(30), 40);
    print(pair.left());
    print(pair.right().value);
    print(reversed.left().value);
    print(reversed.right());
    print(pair is Pair<Item, int>);
    print(pair is Pair<int, Item>);
}
