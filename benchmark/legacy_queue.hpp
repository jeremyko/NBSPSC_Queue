// The original NBSPSC_Queue (commit e29b518), unchanged except for the include
// guard and the namespace. Kept only as the baseline for the benchmark.
// Known defects: do not use it for anything else.
#ifndef NBSPSC_QUEUE_BENCHMARK_LEGACY_QUEUE_HPP
#define NBSPSC_QUEUE_BENCHMARK_LEGACY_QUEUE_HPP

#include <atomic>
#include <cstddef>
#include <type_traits>
#include <vector>

namespace legacy {

const size_t CACHE_LINE_SIZE = 64 ; 

///////////////////////////////////////////////////////////////////////////////
typedef enum __OPERATION_RESULT__
{
    QUEUE_OK  = 0,
    QUEUE_FULL  ,
    QUEUE_EMPTY

} OPERATION_RESULT;

///////////////////////////////////////////////////////////////////////////////
template <typename T, int MAX_ARRAY_CNT>
class NBSPSC_Queue
{
    private:
        std::atomic<std::size_t> write_index_ alignas(CACHE_LINE_SIZE);
        std::atomic<std::size_t> read_index_  alignas(CACHE_LINE_SIZE) ;
        std::vector<T> vec_data_         alignas(CACHE_LINE_SIZE);
        const int ST_QUEUE_DATA_LEN = sizeof (T);
    public:
        //-------------------------------------------------------------------
        NBSPSC_Queue() {
            write_index_ = 0;
            read_index_  = 0;
            vec_data_.reserve(MAX_ARRAY_CNT);
            if(!std::is_trivial<T>::value){
                //non trivial type -> can not use a simple bit by bit copy. 
                //    -> create all objects in advance.
                for(int index=0; index < MAX_ARRAY_CNT; index++){
                    T data;
                    vec_data_.push_back(data);
                }
            }
        }
        //-------------------------------------------------------------------
        OPERATION_RESULT Push(T& queue_data ) {
            std::size_t temp_read_index = read_index_ ;
            if ( write_index_  >= MAX_ARRAY_CNT ) {
                if( temp_read_index == 0 ) {
                    return QUEUE_FULL; 
                } else {
                    write_index_ = 0 ;
                }
            }
            if ( write_index_ < temp_read_index ) {
                if ( write_index_ +1  >= temp_read_index ) {
                    return QUEUE_FULL; 
                }
            }
            vec_data_[write_index_] = queue_data ;
            write_index_++  ;
            return QUEUE_OK ;
        }
        //-------------------------------------------------------------------
        OPERATION_RESULT Pop(T** out_data) {
            std::size_t temp_write_index = write_index_ ;
            if (temp_write_index == read_index_) {
                return QUEUE_EMPTY ;
            } else if ( read_index_ >= MAX_ARRAY_CNT ) {
                if( temp_write_index == 0 ) {
                    return QUEUE_EMPTY ; 
                }
                read_index_ = 0 ;
            }
            *out_data = & vec_data_[read_index_];
            return QUEUE_OK ;
        }
        //-------------------------------------------------------------------
        void CommitPop() {
            read_index_++ ;
        }
        //-------------------------------------------------------------------
        int GetQueueTotalCapacity() {
            return vec_data_.capacity() ;
        }
};

} // namespace legacy

#endif
