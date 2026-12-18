; m4: an assembly file whose names come through .asg - the label written as an alias, the
; global defined under the substituted name - and data reached the same way.
        .asg    _probe_impl, probe
        .asg    _probe_data, pdata
        .asg    B3, RET
        .global probe
        .global pdata
        .global helper

        .sect   ".text:probe"
probe:
        MVKL    pdata, A4
        MVKH    pdata, A4
        LDW     *A4, A4
        NOP     4
        B       RET
        NOP     5

        .sect   ".text"
helper:
        B       RET
        NOP     5

        .data
        .align  4
pdata:  .word   42
        .word   17
