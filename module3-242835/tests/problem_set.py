"""The built-in problem set of the Contest.

Each problem has a statement, a reference solution and its test inputs. The expected outputs come
from the reference solution, so the files in checker/problems cannot drift from it.

  python3 tests/fixtures/problem_set.py --write   rewrite checker/problems from this file
  python3 tests/fixtures/problem_set.py --check   fail if checker/problems differs from this file
"""
import math
import random
import sys
from pathlib import Path

PROBLEMS_DIR = Path(__file__).resolve().parents[2] / "module2-242790" / "checker" / "problems"
SAMPLES = 1  # Public tests in the judge


def rng(key):
    return random.Random(key)


def ints(r, n, lo, hi):
    return [r.randint(lo, hi) for _ in range(n)]


def line_of(r, alphabet, n):
    return "".join(r.choice(alphabet) for _ in range(n))


def is_prime(n):
    if n < 2:
        return False
    d = 2
    while d * d <= n:
        if n % d == 0:
            return False
        d += 1
    return True


def prime_count(n):
    sieve = bytearray([1]) * (n + 1)
    sieve[0:2] = b"\x00\x00"[: min(2, n + 1)]
    for i in range(2, math.isqrt(n) + 1):
        if sieve[i]:
            sieve[i * i :: i] = bytearray(len(range(i * i, n + 1, i)))
    return sum(sieve)


def balanced(text):
    pairs = {")": "(", "]": "[", "}": "{"}
    stack = []
    for c in text:
        if c in "([{":
            stack.append(c)
        elif not stack or stack.pop() != pairs[c]:
            return "NO"
    return "NO" if stack else "YES"


def fib(n):
    a, b = 0, 1
    for _ in range(n):
        a, b = b, a + b
    return a


def brackets_case(r, n, valid):
    out, stack = [], []
    for _ in range(n):
        if stack and r.random() < 0.5:
            out.append({"(": ")", "[": "]", "{": "}"}[stack.pop()])
        else:
            c = r.choice("([{")
            stack.append(c)
            out.append(c)
    while stack:
        out.append({"(": ")", "[": "]", "{": "}"}[stack.pop()])
    if not valid and len(out) > 1:
        i = r.randrange(len(out))
        out[i] = r.choice(")]}([{")
    return "".join(out) + "\n"


def numbers_case(r, n, lo, hi):
    return f"{n}\n{' '.join(map(str, ints(r, n, lo, hi)))}\n"


def make_max():
    r = rng("max-of-n")
    return [
        "1\n7\n", "5\n3 9 2 9 1\n", "4\n-5 -2 -9 -2\n", "3\n0 0 0\n",
        numbers_case(r, 10, -1000, 1000), numbers_case(r, 1000, -10**9, 10**9),
        numbers_case(r, 20000, -10**9, 10**9), "2\n-1000000000 1000000000\n",
    ]


def solve_max(text):
    return str(max(map(int, text.split()[1:]))) + "\n"


def make_reverse():
    r = rng("reverse-line")
    letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 "
    return ["hello\n", "a\n", "racecar\n", "Hello World 42\n", "  two  spaces  \n"] + [
        line_of(r, letters, n) + "\n" for n in (10, 100, 1000)
    ]


def solve_reverse(text):
    return text.rstrip("\n")[::-1] + "\n"


def solve_fizzbuzz(text):
    n = int(text)
    out = []
    for i in range(1, n + 1):
        out.append("FizzBuzz" if i % 15 == 0 else "Fizz" if i % 3 == 0 else "Buzz" if i % 5 == 0 else str(i))
    return "\n".join(out) + "\n"


def make_prime():
    r = rng("is-prime")
    return [f"{n}\n" for n in (1, 2, 15, 97, 7919, 999999937, 1000000000, 999999000 + 1)] + [
        f"{r.randint(1, 10**9)}\n" for _ in range(4)
    ]


def solve_prime(text):
    return "YES\n" if is_prime(int(text)) else "NO\n"


def solve_fib(text):
    return str(fib(int(text))) + "\n"


def make_gcd():
    r = rng("gcd-lcm")
    return ["12 18\n", "1 1\n", "7 13\n", "1000000000 1000000000\n", "999999937 1000000000\n"] + [
        f"{r.randint(1, 10**9)} {r.randint(1, 10**9)}\n" for _ in range(3)
    ]


def solve_gcd(text):
    a, b = map(int, text.split())
    g = math.gcd(a, b)
    return f"{g} {a // g * b}\n"


def make_sort():
    r = rng("sort-numbers")
    return [
        "1\n5\n", "5\n5 4 3 2 1\n", "6\n3 3 1 1 2 2\n", "4\n-1 -1 -1 -1\n",
        numbers_case(r, 50, -100, 100), numbers_case(r, 2000, -10**9, 10**9),
        numbers_case(r, 20000, -10**9, 10**9), "3\n1000000000 -1000000000 0\n",
    ]


def solve_sort(text):
    return " ".join(map(str, sorted(map(int, text.split()[1:])))) + "\n"


def make_vowels():
    r = rng("count-vowels")
    letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ "
    return ["hello\n", "AEIOU aeiou\n", "rhythm\n", "x\n"] + [line_of(r, letters, n) + "\n" for n in (50, 500, 5000)] + ["bcdfg\n"]


def solve_vowels(text):
    return str(sum(c in "aeiouAEIOU" for c in text)) + "\n"


def make_primecount():
    return [f"{n}\n" for n in (1, 2, 10, 100, 1000, 100000, 2000000, 5000000)]


def solve_primecount(text):
    return str(prime_count(int(text))) + "\n"


def make_brackets():
    r = rng("balanced-brackets")
    return ["()\n", "(]\n", "([{}])\n", "((\n", "}{\n"] + [
        brackets_case(r, n, valid) for n, valid in ((20, True), (20, False), (5000, True), (5000, False))
    ]


def solve_brackets(text):
    return balanced(text.strip()) + "\n"


def solve_sum(text):
    a, b = map(int, text.split())
    return f"{a + b}\n"


GUIDES = {
    "sum-01": ("Read both integers. Add them and print the result.", "O(1) time and O(1) extra space."),
    "max-of-n": ("Start with the first integer as the maximum. Replace it when you read a larger integer.",
                 "O(n) time and O(1) extra space when you read one integer at a time."),
    "reverse-line": ("Read the whole line, including spaces. Print its characters from last to first.",
                     "O(n) time and O(n) space to hold the line."),
    "fizzbuzz": ("For each number, check divisibility by 15 first. Then check 3 and 5.",
                 "O(n) checks and O(1) extra space when you print each result at once."),
    "is-prime": ("Reject 1. Try each divisor from 2 through the square root of n.",
                 "O(sqrt(n)) time and O(1) extra space."),
    "fibonacci": ("Keep the two current Fibonacci numbers. Update both once for each step from 0 to n.",
                  "O(n) time and O(1) extra space. Use 64-bit integers."),
    "gcd-lcm": ("Find the GCD with Euclid's algorithm. Divide a by the GCD, then multiply by b to find the LCM.",
                "O(log(min(a, b))) time and O(1) extra space. Use 64-bit integers."),
    "sort-numbers": ("Read all n integers. Sort them with your language's standard sort function.",
                     "O(n log n) time with a comparison sort. Store n integers."),
    "count-vowels": ("Read the line. Add one for each letter in AEIOU or aeiou.",
                     "O(n) time and O(1) extra space beyond the input line."),
    "prime-count": ("Use a sieve. For each prime p, mark its multiples from p squared through n.",
                    "O(n log log n) time and O(n) space."),
    "balanced-brackets": ("Push each opening bracket onto a stack. Match each closing bracket against the stack's top.",
                          "Reject unmatched brackets. Use O(n) time and O(n) extra space."),
}

EXTRA_EXAMPLES = {
    "sum-01": ("-7 7\n", "0 -3\n"),
    "max-of-n": ("4\n-8 -3 -12 -5\n", "5\n4 1 9 9 2\n"),
    "reverse-line": ("blue sky\n", "1221\n"),
    "fizzbuzz": ("4\n", "6\n"),
    "is-prime": ("29\n", "49\n"),
    "fibonacci": ("6\n", "12\n"),
    "gcd-lcm": ("8 12\n", "9 10\n"),
    "sort-numbers": ("4\n2 -3 0 2\n", "3\n4 1 -1\n"),
    "count-vowels": ("Tea Time\n", "sky\n"),
    "prime-count": ("5\n", "20\n"),
    "balanced-brackets": ("{[()]}\n", "([)]\n"),
}


PROBLEMS = [
    {
        "key": "sum-01", "title": "Sum 01",
        "text": "Read two integers on one line. Print their sum.",
        "limits": "Each integer is between -10^9 and 10^9.",
        "tests": lambda: ["2 3\n", "-4 10\n", "1000000 2000000\n"], "solve": solve_sum,
    },
    {
        "key": "max-of-n",
        "title": "Largest Number",
        "text": "The first line holds n. The second line holds n integers.\nPrint the largest of them.",
        "limits": "1 <= n <= 100000. Each integer fits in the range -10^9 to 10^9.",
        "tests": make_max, "solve": solve_max,
    },
    {
        "key": "reverse-line",
        "title": "Reverse a Line",
        "text": "Read one line of text and print it with the characters in reverse order.",
        "limits": "The line has 1 to 5000 characters: letters, digits and spaces.",
        "tests": make_reverse, "solve": solve_reverse,
    },
    {
        "key": "fizzbuzz",
        "title": "FizzBuzz",
        "text": "Read n. Print the numbers 1 to n, one per line.\nPrint Fizz for a multiple of 3, Buzz for a multiple of 5 and FizzBuzz for a multiple of both.\nPrint the word instead of the number.",
        "limits": "1 <= n <= 100000.",
        "tests": lambda: [f"{n}\n" for n in (1, 3, 5, 15, 16, 100, 1000, 100000)], "solve": solve_fizzbuzz,
    },
    {
        "key": "is-prime",
        "title": "Prime Test",
        "text": "Read n. Print YES if n is a prime number. Print NO if it is not.",
        "limits": "1 <= n <= 10^9.",
        "tests": make_prime, "solve": solve_prime,
    },
    {
        "key": "fibonacci",
        "title": "Fibonacci Number",
        "text": "The Fibonacci numbers start with F(0) = 0 and F(1) = 1. Each next number is the sum of the two before it.\nRead n and print F(n).",
        "limits": "0 <= n <= 90. The answer fits in a signed 64-bit integer.",
        "tests": lambda: [f"{n}\n" for n in (0, 1, 2, 10, 30, 50, 80, 90)], "solve": solve_fib,
    },
    {
        "key": "gcd-lcm",
        "title": "GCD and LCM",
        "text": "Read two positive integers a and b on one line.\nPrint their greatest common divisor and their least common multiple, separated by one space.",
        "limits": "1 <= a, b <= 10^9. The least common multiple fits in a signed 64-bit integer.",
        "tests": make_gcd, "solve": solve_gcd,
    },
    {
        "key": "sort-numbers",
        "title": "Sort the Numbers",
        "text": "The first line holds n. The second line holds n integers.\nPrint the integers in ascending order on one line, separated by single spaces.",
        "limits": "1 <= n <= 20000. Each integer fits in the range -10^9 to 10^9.",
        "tests": make_sort, "solve": solve_sort,
    },
    {
        "key": "count-vowels",
        "title": "Count the Vowels",
        "text": "Read one line of text. Print how many of its letters are vowels (a, e, i, o, u).\nUpper case and lower case letters both count.",
        "limits": "The line has 1 to 5000 characters. It contains letters and spaces.",
        "tests": make_vowels, "solve": solve_vowels,
    },
    {
        "key": "prime-count",
        "title": "Count the Primes",
        "text": "Read n. Print how many prime numbers are less than or equal to n.\nA solution that tests every number one by one is too slow for the large tests.",
        "limits": "1 <= n <= 5000000.",
        "tests": make_primecount, "solve": solve_primecount,
    },
    {
        "key": "balanced-brackets",
        "title": "Balanced Brackets",
        "text": "Read one line made of the characters ( ) [ ] { }.\nPrint YES if every bracket closes in the right order. Print NO if it does not.",
        "limits": "The line has 2 to 10000 characters.",
        "tests": make_brackets, "solve": solve_brackets,
    },
]


def statement(problem, inputs):
    examples = [inputs[0], *EXTRA_EXAMPLES[problem["key"]]]
    if set(examples) & set(inputs[SAMPLES:]):
        raise ValueError(f"Statement exposes a hidden input for {problem['key']}")
    sections = [problem["title"], problem["text"], f"**Constraints**\n{problem['limits']}"]
    for number, given in enumerate(examples, 1):
        expected = problem["solve"](given).rstrip("\n")
        sections.append(f"**Example {number}**\nInput\n{given}Output\n{expected}")
    return "\n\n".join(sections) + "\n"


def build(problem):
    files = {}
    inputs = problem["tests"]()
    for number, text in enumerate(inputs, 1):
        files[f"{number}.in"] = text
        files[f"{number}.out"] = problem["solve"](text)
    files["samples"] = f"{SAMPLES}\n"
    files["statement.txt"] = statement(problem, inputs)
    files["solution.txt"] = "\n\n".join(GUIDES[problem["key"]]) + "\n"
    return files


def main(mode):
    differs = []
    for problem in PROBLEMS:
        folder = PROBLEMS_DIR / problem["key"]
        for name, text in build(problem).items():
            path = folder / name
            if mode == "--write":
                folder.mkdir(parents=True, exist_ok=True)
                path.write_bytes(text.encode())
            elif not path.is_file() or path.read_bytes().replace(b"\r\n", b"\n") != text.encode():
                differs.append(str(path))
    if differs:
        print("differs from problem_set.py:", *differs, sep="\n  ")
        return 1
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.argv[1] not in ("--write", "--check"):
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1]))
