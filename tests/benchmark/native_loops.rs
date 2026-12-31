// Build with rustc -O. Same binary64 workloads as native_loops.cpp.
use std::hint::black_box;
use std::time::Instant;

fn measure(name: &str, n: f64, expected: f64, kernel: impl Fn(f64) -> f64) {
    let mut samples = Vec::with_capacity(7);
    for trial in 0..8 {
        let start = Instant::now();
        let result = black_box(kernel(black_box(n)));
        let elapsed = start.elapsed();
        assert_eq!(result, expected);
        if trial != 0 { samples.push(elapsed); }
    }
    samples.sort();
    println!("{} median ms: {}", name, samples[3].as_secs_f64() * 1000.0);
}

fn main() {
    measure("numeric", 1_000_000.0, 2_000_000.0, |mut n| {
        let mut sum = 0.0;
        while n > 0.0 { sum += 2.0; n -= 1.0; }
        sum
    });
    measure("local-pair", 200_000.0, 600_000.0, |mut n| {
        let mut sum = 0.0;
        let delta = 3.0;
        while n > 0.0 { sum += delta; n -= 1.0; }
        sum
    });
    measure("locals", 200_000.0, 900_000.0, |mut n| {
        let mut sum = 0.0;
        while n > 0.0 { sum += n % 10.0; n -= 1.0; }
        sum
    });
}
