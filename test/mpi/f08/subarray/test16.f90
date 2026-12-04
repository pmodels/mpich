!
! Copyright (C) by Argonne National Laboratory
! SPDX-License-Identifier: Apache-2.0
!

! Sections with gaps in a lower dimension, e.g. a(1:20:2,:) or c(1:10,:,:)

program main
    use mpi_f08
    implicit none

    integer :: rank, ierr, errs
    integer :: i, j, k
    integer, dimension(20,3) :: a, a_recv, a_exp
    integer, dimension(2,4,3) :: b, b_recv, b_exp
    integer, dimension(20,3,2) :: c, c_recv, c_exp
    integer :: a_flat(30), b_flat(12), c_flat(60)
    type(MPI_Status) status

    errs = 0

    call MTest_Init(ierr)
    call mpi_comm_rank(MPI_COMM_WORLD, rank, ierr)

    a = reshape([((100 * j + i, i = 1, 20), j = 1, 3)], [20, 3])
    b = reshape([(((100 * k + 10 * j + i, i = 1, 2), j = 1, 4), k = 1, 3)], [2, 4, 3])
    c = reshape([(((1000 * k + 100 * j + i, i = 1, 20), j = 1, 3), k = 1, 2)], [20, 3, 2])

    if (rank .eq. 0) then
        ! strided send, contiguous receive
        call mpi_send(a(1:20:2,:), 30, MPI_INTEGER, 1, 1, MPI_COMM_WORLD, ierr)
        call mpi_send(b(:,1:4:2,:), 12, MPI_INTEGER, 1, 2, MPI_COMM_WORLD, ierr)
        call mpi_send(c(1:10,:,:), 60, MPI_INTEGER, 1, 3, MPI_COMM_WORLD, ierr)
        ! contiguous send, strided receive
        a_flat = reshape(a(1:20:2,:), [30])
        b_flat = reshape(b(:,1:4:2,:), [12])
        c_flat = reshape(c(1:10,:,:), [60])
        call mpi_send(a_flat, 30, MPI_INTEGER, 1, 4, MPI_COMM_WORLD, ierr)
        call mpi_send(b_flat, 12, MPI_INTEGER, 1, 5, MPI_COMM_WORLD, ierr)
        call mpi_send(c_flat, 60, MPI_INTEGER, 1, 6, MPI_COMM_WORLD, ierr)
    else if (rank .eq. 1) then
        a_flat = -1
        call mpi_recv(a_flat, 30, MPI_INTEGER, 0, 1, MPI_COMM_WORLD, status, ierr)
        call check("send a(1:20:2,:)", a_flat, reshape(a(1:20:2,:), [30]))

        b_flat = -1
        call mpi_recv(b_flat, 12, MPI_INTEGER, 0, 2, MPI_COMM_WORLD, status, ierr)
        call check("send b(:,1:4:2,:)", b_flat, reshape(b(:,1:4:2,:), [12]))

        c_flat = -1
        call mpi_recv(c_flat, 60, MPI_INTEGER, 0, 3, MPI_COMM_WORLD, status, ierr)
        call check("send c(1:10,:,:)", c_flat, reshape(c(1:10,:,:), [60]))

        ! elements outside the section must stay -1
        a_exp = -1
        a_exp(1:20:2,:) = a(1:20:2,:)
        a_recv = -1
        call mpi_recv(a_recv(1:20:2,:), 30, MPI_INTEGER, 0, 4, MPI_COMM_WORLD, status, ierr)
        call check("recv a(1:20:2,:)", reshape(a_recv, [60]), reshape(a_exp, [60]))

        b_exp = -1
        b_exp(:,1:4:2,:) = b(:,1:4:2,:)
        b_recv = -1
        call mpi_recv(b_recv(:,1:4:2,:), 12, MPI_INTEGER, 0, 5, MPI_COMM_WORLD, status, ierr)
        call check("recv b(:,1:4:2,:)", reshape(b_recv, [24]), reshape(b_exp, [24]))

        c_exp = -1
        c_exp(1:10,:,:) = c(1:10,:,:)
        c_recv = -1
        call mpi_recv(c_recv(1:10,:,:), 60, MPI_INTEGER, 0, 6, MPI_COMM_WORLD, status, ierr)
        call check("recv c(1:10,:,:)", reshape(c_recv, [120]), reshape(c_exp, [120]))
    end if

    call MTest_Finalize(errs)

contains

    subroutine check(name, got, expected)
        character(len=*), intent(in) :: name
        integer, intent(in) :: got(:), expected(:)
        integer :: n

        n = count(got .ne. expected)
        if (n .gt. 0) then
            print *, name, ": ", n, " of ", size(got), " elements are wrong"
            errs = errs + 1
        end if
    end subroutine check
end program
