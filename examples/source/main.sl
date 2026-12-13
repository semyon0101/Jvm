import stats;

class Counter {
    field total: int;
    fn add(value: int) -> int {
        this.total = this.total + value;
        return this.total;
    }
}

class Calibrated extends Counter {
    fn add(value: int) -> int {
        this.total = this.total + stats.scale(value);
        return this.total;
    }
}

fn update(sensor: Counter, value: int) -> int {
    return sensor.add(stats.checked(value));
}

fn main() -> int {
    let first = new Counter();
    let second: Counter = new Calibrated();
    let window = array(2);
    let sample = 0;
    while (read(sample)) {
        try {
            window[0] = update(first, sample);
            window[1] = update(second, sample);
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
