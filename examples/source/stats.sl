export fn scale(value: int) -> int {
    return value * 2;
}

export fn checked(value: int) -> int {
    if (value < 0) { throw 42; }
    return value;
}
