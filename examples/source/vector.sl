// Fixed-size typed arrays are provided by the VM. Growth is implemented here.
export class Vector<T> {
    private field data: T[] = new T[1];
    private field used: int = 0;

    fn push(value: T) {
        if (this.used == len(this.data)) {
            let buffer = new T[len(this.data) * 2];
            let i = 0;
            while (i < this.used) {
                buffer[i] = this.data[i];
                i = i + 1;
            }
            free(this.data);
            this.data = buffer;
        }
        this.data[this.used] = value;
        this.used = this.used + 1;
    }

    fn get(index: int) -> T {
        if (index < 0 || index >= this.used) { throw 12; }
        return this.data[index];
    }

    fn size() -> int { return this.used; }

    fn close() { free(this.data); }
}
