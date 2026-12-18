/* m4: the C half - calls the assembly's routine by the name .asg gave it. */
extern int _probe_impl(void);
extern int _probe_data;
int main(void) { return _probe_impl() + _probe_data - 42; }
