import stats;

class Counter {
    field total: int;
    fn add(value: int) -> int {
        this.total = this.total + value;
        return this.total;
    }
}

class DoubledCounter extends Counter {
    fn add(value: int) -> int {
        this.total = this.total + stats.scale(value);
        return this.total;
    }
}

fn update(counter: Counter, value: int) -> int {
    return counter.add(stats.checked(value));
}

fn main() -> int {
    let first = new Counter();
    let second: Counter = new DoubledCounter();
    let window = array(2);
    let value = 0;
    while (read(value)) {
        try {
            window[0] = update(first, value);
            window[1] = update(second, value);
        } catch (code) {
            print(code);
        }
    }
    print(window[0]);
    print(window[1]);
    free(window);
    free(first);
    free(second);
    return 0;
}
