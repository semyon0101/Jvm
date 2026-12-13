import vector;

class Reading {
    field value: int;
    constructor(value: int) { this.value = value; }
}

fn main() {
    let numbers: vector.Vector<int> = new vector.Vector<int>();
    let i = 1;
    while (i <= 6) {
        numbers.push(i * 10);
        i = i + 1;
    }

    let readings = new vector.Vector<Reading>();
    readings.push(new Reading(41));

    print(numbers.size());
    print(numbers.get(5));
    print(readings.size());
    print(readings.get(0).value);
    try { numbers.get(6); } catch (code) { print(code); }

    let reading = readings.get(0);
    readings.close();
    free(reading);
    free(readings);
    numbers.close();
    free(numbers);
}
